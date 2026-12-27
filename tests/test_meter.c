/* Native tests exercise the production measurement and calibration code.
 * The factory sequence uses RAM for flash and synthetic ADC readings. */

#include "calibration.h"
#include "drawing.h"
#include "lcd.h"
#include "measurements.h"
#include "middle/adc.h"
#include "middle/flash.h"
#include "sys_utils.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Test fixture and prototypes
// -----------------------------------------------------------------------------

static const wm_calibration_t points = {
    .current_zero = 1000, .current_5a = 7000, .current_10a = 12500,
    .knob_min = 100, .knob_max = 3916
};
static wm_calibration_t saved;
static unsigned writes, samples, knob_samples;
static bool fail_save;

static void test_conversions(void);
static void test_sampling(void);
static void test_guard(void);
static void test_alarm(void);
static void test_factory_sequence(void);

// -----------------------------------------------------------------------------
// Tests
// -----------------------------------------------------------------------------

int main(void)
{
    test_conversions();
    test_sampling();
    test_guard();
    test_alarm();
    test_factory_sequence();
    puts("WM150 measurement and calibration tests passed");
    return 0;
}

static void test_conversions(void)
{
    assert(read_calibrated_current_ma(900, &points) == 0);
    assert(read_calibrated_current_ma(1000, &points) == 0);
    assert(read_calibrated_current_ma(4000, &points) == 2500);
    assert(read_calibrated_current_ma(7000, &points) == 5000);
    assert(read_calibrated_current_ma(9750, &points) == 7500);
    assert(read_calibrated_current_ma(12500, &points) == 10000);
    assert(read_calibrated_current_ma(34500, &points) == 30000);
    assert(voltage_from_adc_mv(120000) == 24261);
    assert(voltage_from_adc_mv(WM_ADC_SUM_MAX) == 52987);
    assert(auxiliary_from_adc_mv(65536) == 1500);

    assert(pulse_width_from_adc_us(99, &points) == 1500);
    assert(pulse_width_from_adc_us(100, &points) == 2000);
    assert(pulse_width_from_adc_us(2000, &points) == 1500);
    assert(pulse_width_from_adc_us(3900, &points) == 1000);
    assert(pulse_width_from_adc_us(4095, &points) == 1000);
    wm_calibration_t invalid = {0};
    assert(pulse_width_from_adc_us(0, &invalid) == 1000);
    assert(read_calibrated_current_ma(5000, &invalid) == 0);
}

static void test_sampling(void)
{
    wm_meter_t meter = {0};
    wm_measurements_t *m = &meter.reading;
    initialize_current_filter(&meter, 10000, 1000);
    m->voltage_mv = 24500;
    for (unsigned ms = 1; ms <= 3600000; ++ms)
    {
        sample_measurements(&meter, 10000, 1000);
        if (ms == 20)
        {
            assert(m->history_index == 0);
        }
        if (ms == 21)
        {
            assert(m->history_index == 1 && m->history[0] == 100);
        }
    }
    assert(m->history_index == 3600000 / 21 % 500);
    assert(m->peak_current_deciamps == 100 && m->peak_power_mw == 245000);
    assert(m->capacity_mah == 10000 && m->energy_mwh == 245000);

    /* At 5 kW the intermediate product exceeds 32 bits. */
    wm_meter_t high = {0};
    initialize_current_filter(&high, 100000, 1000);
    high.reading.voltage_mv = 50000;
    for (unsigned i = 0; i < 3600; ++i)
    {
        sample_measurements(&high, 100000, 1000);
    }
    assert(high.reading.power_mw == 5000000 && high.reading.energy_mwh == 5000);
}

static void test_guard(void)
{
    wm_meter_t meter = {0};
    wm_measurements_t *m = &meter.reading;
    initialize_current_filter(&meter, 0, 1450);
    for (unsigned ms = 0; ms < 3600; ++ms)
    {
        sample_measurements(&meter, 1000, 1100);
    }
    assert(m->startup_guard && !release_startup_guard(m));
    assert(m->history_index == 0 && m->capacity_mah == 1);
    sample_measurements(&meter, 1000, 1098);
    assert(m->pulse_width_us == 1100);  /* Ignore changes of 2 us or less. */
    sample_measurements(&meter, 1000, 1097);
    assert(release_startup_guard(m) && !m->startup_guard);
    for (unsigned i = 0; i < 21; ++i)
    {
        sample_measurements(&meter, 1000, 1300);
    }
    assert(m->current_ma == 952 && m->pulse_width_us == 1300);
}

static void test_alarm(void)
{
    wm_voltage_alert_t alert = {0};
    for (unsigned i = 0; i < 21; ++i)
    {
        assert(!update_voltage_alert(&alert, 5999, 1999, 6000));
    }
    assert(!update_voltage_alert(&alert, 5999, 2000, 6000));
    for (unsigned i = 0; i < 22; ++i)
    {
        assert(update_voltage_alert(&alert, 5999, 1999, 6000) == (i == 21));
    }
    assert(alert.active && !update_voltage_alert(&alert, 6300, 1999, 6000));
    for (unsigned i = 0; i < 22; ++i)
    {
        assert(update_voltage_alert(&alert, 6301, 1999, 6000) == (i == 21));
    }
    assert(!alert.active);
}

static void test_factory_sequence(void)
{
    wm_calibration_t cal;
    memset(&saved, 0xFF, sizeof(saved));
    assert(!load_meter_calibration(&cal) && writes == 0);
    service_factory_setup(&cal);  /* Only after the splash deadline. */
    assert(writes == 4 && saved.stage == 0x55);
    assert(saved.current_zero == 1000 && saved.current_5a == 7000);
    assert(saved.current_10a == 12500 && saved.voltage_at_5a == 120000);
    assert(saved.knob_min == 100 && saved.knob_max == 3916);
    assert(saved.upper_span == 5500 && saved.upper_intercept == -1363);
    assert(load_meter_calibration(&cal) && writes == 4);

    saved.board_id[0]++;
    assert(!load_meter_calibration(&cal));
    service_factory_setup(&cal);
    assert(writes == 4);
    saved.board_id[0]--;
    saved.current_10a = saved.current_5a;
    assert(!load_meter_calibration(&cal));
    service_factory_setup(&cal);
    assert(writes == 4);

    /* An interrupted factory run can resume at the 10 A checkpoint. */
    memset(saved.board_id, 0xFF, sizeof(saved.board_id));
    saved.stage = 0x33;
    fail_save = true;
    assert(!load_meter_calibration(&cal));
    service_factory_setup(&cal);
    assert(writes == 4);
    fail_save = false;
    knob_samples = 0;
    assert(!load_meter_calibration(&cal));
    service_factory_setup(&cal);
    assert(writes == 6);
    assert(load_meter_calibration(&cal));
}

// -----------------------------------------------------------------------------
// Simulated factory fixture
// -----------------------------------------------------------------------------

uint32_t current_adc_sum(void)
{
    unsigned index = samples++ % 10;
    assert(samples < 200);
    /* Only the eight inner samples should survive the trimmed mean. */
    if (index == 0 || index == 9)
    {
        return index == 0 ? 0U : WM_ADC_SUM_MAX;
    }
    switch (saved.stage)
    {
    case 0xFFFF: return points.current_zero;
    case 0x22:   return points.current_5a;
    case 0x33:   return points.current_10a;
    default:     assert(false); return 0;
    }
}

uint16_t average_pulse_control_adc(void)
{
    assert(knob_samples < 40);
    return knob_samples++ == 0 ? points.knob_min : points.knob_max;
}

bool load_factory_calibration(wm_calibration_t *cal)
{
    *cal = saved;
    return saved.stage != UINT16_MAX;
}

bool save_factory_calibration(const wm_calibration_t *cal)
{
    if (fail_save)
    {
        return false;
    }
    saved = *cal;
    ++writes;
    return true;
}

void read_calibration_id(uint16_t id[4])
{
    for (unsigned i = 0; i < 4; ++i)
    {
        id[i] = (uint16_t)(10 + i);
    }
}

void lcd_draw_text_8x16(int x, int y, const char *text, uint16_t fg, uint16_t bg)
{
    assert(x >= 0 && x + 8 * strlen(text) <= 320 && y >= 0 && y + 16 <= 240);
    assert(fg == 0xFFFF && bg == 0);
}

uint32_t voltage_adc_sum(void) { return 120000; }
bool adc_scan_healthy(void) { return true; }
void delay_ms(uint32_t ms) { (void)ms; }
void start_notification_tones(uint16_t tone) { (void)tone; }
void schedule_alert_tone(uint16_t tone) { (void)tone; }
void stop_alert_tone(void) {}
void lcd_clear(uint16_t color) { (void)color; }
