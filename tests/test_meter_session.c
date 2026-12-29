/* Foreground settings and calibration with real meter math and RAM flash. */

#include "meter_model.h"
#include "meter_session.h"
#include "middle/settings_flash.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t pages[2][WM_SETTINGS_PAGE_SIZE];
static uint32_t fail_write;
static unsigned erases;

static void test_lifecycle(void);
static void test_zero_shift(void);
static void test_clear_and_save(void);
static void test_capture_rejection(void);
static void test_preview_charge(void);
static void test_interrupted_edit(void);
static void blank_boot(wm_session_t *s);
static bool capture(wm_session_t *s, wm_channel_t channel, wm_point_t point,
                    uint32_t value, uint16_t code);
static uint8_t *lookup(uint32_t address);

// -----------------------------------------------------------------------------
// Lifecycle and independent saves
// -----------------------------------------------------------------------------

int main(void)
{
    test_lifecycle();
    test_zero_shift();
    test_clear_and_save();
    test_capture_rejection();
    test_preview_charge();
    test_interrupted_edit();
    puts("WM150 calibration capture and settings lifecycle tests passed");
    return 0;
}

static void test_lifecycle(void)
{
    wm_session_t s;
    blank_boot(&s);
    assert(s.working.font_policy == WM_FONT_SMALL && !wm_session_calibration_dirty(&s));
    /* Five-channel bench captures, including the independent 3 A check. */
    const wm_curve_t *current = &s.curves.channel[WM_CURRENT];
    const uint16_t check_q4 = WM_FAST_DUAL_ADC ? 2434 : 2449;
    const uint32_t check_ma = WM_FAST_DUAL_ADC ? 3004 : 2998;
#if WM_FAST_DUAL_ADC
    assert(wm_convert_q4(current, 1584) == 0);
    assert(wm_convert_q4(current, 1867) == 1000);
    assert(wm_convert_q4(current, 2999) == 5000);
    assert(wm_convert_q4(&s.curves.channel[WM_VOLTAGE], 301) == 0);
    assert(wm_convert_q4(&s.curves.channel[WM_VOLTAGE], 29883) == 24186);
#else
    assert(wm_convert_q4(current, 1597) == 0);
    assert(wm_convert_q4(current, 1882) == 1000);
    assert(wm_convert_q4(current, 3017) == 5000);
    assert(wm_convert_q4(&s.curves.channel[WM_VOLTAGE], 294) == 0);
    assert(wm_convert_q4(&s.curves.channel[WM_VOLTAGE], 29885) == 24182);
#endif
    assert(wm_convert_q4(current, check_q4) == check_ma);
    assert(wm_session_stage_layout(&s, WM_FONT_KNOB));
    assert(capture(&s, WM_VOLTAGE, WM_POINT_ZERO, 0, 0));
    assert(s.working.channel[WM_VOLTAGE].has_zero);
    assert(capture(&s, WM_VOLTAGE, WM_POINT_A, 12000, 900));
    assert(capture(&s, WM_VOLTAGE, WM_POINT_B, 32000, 2450));

    /* Capture a fractional zero and then freeze until foreground finishes. */
    assert(wm_capture_start(&s, WM_CURRENT, WM_POINT_ZERO, 0));
    uint16_t scan[] = {500, 1000, 100, 600, 2000};
    for (unsigned i = 0; i < 953; ++i)
    {
        scan[WM_RANK_CURRENT] = 100 + i % 2;
        wm_capture_sample(&s, scan);
    }
    assert(s.capture.state == WM_CAPTURE_READY && s.capture.count == 953);
    scan[WM_RANK_CURRENT] = 3000;
    wm_capture_sample(&s, scan);
    assert(wm_capture_finish(&s));
    assert(s.capture.raw[WM_CURRENT].minimum == 100 && s.capture.raw[WM_CURRENT].maximum == 101);
    assert(s.working.channel[WM_CURRENT].zero_q4 == 1608);
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_B));
    assert(capture(&s, WM_CURRENT, WM_POINT_A, 5000, 1100));
    assert(capture(&s, WM_CURRENT, WM_POINT_B, 10000, 1600));
    assert(wm_session_calibration_dirty(&s) && erases == 0);
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_OK);
    assert(s.store.committed.font_policy == WM_FONT_SMALL && s.working.font_policy == WM_FONT_KNOB);
    assert(!wm_session_calibration_dirty(&s) && erases == 2);

    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_B));
    assert(!s.working.channel[WM_CURRENT].b.value && !s.working.channel[WM_CURRENT].b.adc_q4);
    assert(wm_session_write(&s, WM_SAVE_LAYOUT) == WM_STORE_OK);
    assert(s.store.committed.font_policy == WM_FONT_KNOB);
    assert(s.store.committed.channel[WM_CURRENT].b.value == 10000);
    assert(wm_session_calibration_dirty(&s));
    assert(wm_session_boot(&s) == WM_STORE_OK && erases == 4);
    assert(s.working.channel[WM_CURRENT].zero_q4 == 1608 && s.working.channel[WM_VOLTAGE].has_zero);
    assert(s.working.font_policy == WM_FONT_KNOB && !wm_session_calibration_dirty(&s));

    assert(wm_session_stage_layout(&s, WM_FONT_LARGE));
    for (unsigned channel = 0; channel < WM_CHANNEL_COUNT; ++channel)
    {
        assert(wm_session_clear(&s, channel, WM_POINT_B));
        assert(wm_session_clear(&s, channel, WM_POINT_A));
        assert(s.working.channel[channel].has_zero);
    }
    assert(wm_convert_q4(&s.curves.channel[WM_CURRENT], 1608) == 0);
    assert(wm_convert_q4(&s.curves.channel[WM_CURRENT], 65520) == 160000);
    assert(wm_convert_q4(&s.curves.channel[WM_VOLTAGE], 1536 * 16) == 19875);
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_ZERO));
    assert(!s.working.channel[WM_CURRENT].has_zero && !s.working.channel[WM_CURRENT].zero_q4);
    assert(wm_session_cancel(&s) && !wm_session_calibration_dirty(&s));
    assert(s.working.font_policy == WM_FONT_LARGE && s.working.channel[WM_CURRENT].has_zero);
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_A));
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_OK && erases == 6);
    assert(wm_session_boot(&s) == WM_STORE_OK);
    assert(s.working.font_policy == WM_FONT_KNOB && !s.working.channel[WM_CURRENT].a.value);
    assert(s.working.channel[WM_VOLTAGE].b.value == 32000);
    assert(wm_session_write(&s, WM_DESTROY_SETTINGS) == WM_STORE_OK && erases == 8);
    assert(!s.store.has_record && wm_convert_q4(&s.curves.channel[WM_CURRENT], 1600 * 16) == 10000);
    assert(wm_session_write(&s, WM_SAVE_LAYOUT) == WM_STORE_DESTROYED);
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_DESTROYED);
    assert(wm_session_boot(&s) == WM_STORE_OK && s.working.font_policy == WM_FONT_SMALL);
    assert(wm_convert_q4(current, check_q4) == check_ma && erases == 8);
}

static void test_zero_shift(void)
{
    wm_session_t s;
    blank_boot(&s);
    const wm_channel_cal_t *cal = &s.working.channel[WM_CURRENT];
    const wm_curve_t *curve = &s.curves.channel[WM_CURRENT];
    wm_curve_t initial = *curve;
    const uint16_t span_a = cal->a.adc_q4 - cal->zero_q4;
    const uint16_t span_b = cal->b.adc_q4 - cal->zero_q4;
    const uint16_t shifted_b = cal->b.adc_q4 + 20 * 16;
    const uint16_t voltage_zero = s.working.channel[WM_VOLTAGE].zero_q4;
    assert(!wm_capture_start(&s, WM_CURRENT, WM_POINT_ZERO_SHIFT, 1));
    assert(!wm_session_clear(&s, WM_CURRENT, WM_POINT_ZERO_SHIFT));

    /* The new zero can exceed the old A. Both spans move together even
     * across repeated shifts of the working copy before a save. */
    assert(capture(&s, WM_CURRENT, WM_POINT_ZERO_SHIFT, 0, 120));
    assert(cal->zero_q4 == 120 * 16 && cal->a.adc_q4 == 120 * 16 + span_a);
    assert(cal->b.adc_q4 == 120 * 16 + span_b);
    assert(capture(&s, WM_CURRENT, WM_POINT_ZERO_SHIFT, 0, 0));
    assert(cal->has_zero && !cal->zero_q4);
    assert(cal->a.adc_q4 == span_a && cal->b.adc_q4 == span_b);
    assert(curve->slope_q32[0] == initial.slope_q32[0]);
    assert(curve->slope_q32[1] == initial.slope_q32[1]);
    assert(wm_convert_q4(curve, 2449 - initial.zero_q4) == wm_convert_q4(&initial, 2449));
    assert(s.working.channel[WM_VOLTAGE].zero_q4 == voltage_zero && !erases);
    assert(wm_session_cancel(&s) && !wm_session_calibration_dirty(&s));

    /* A fits but B would wrap if narrowed before checking. Reject the
     * complete edit, including the new zero. */
    assert(!capture(&s, WM_CURRENT, WM_POINT_ZERO_SHIFT, 0, 4050));
    assert(!wm_session_calibration_dirty(&s) && curve->zero_q4 == initial.zero_q4);
    assert(!capture(&s, WM_CURRENT, WM_POINT_ZERO_SHIFT, 0, 4095));
    assert(!wm_session_calibration_dirty(&s));

    /* Preserve a B-only calibration and use the effective zero when cleared. */
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_A));
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_ZERO));
    assert(capture(&s, WM_CURRENT, WM_POINT_ZERO_SHIFT, 0, 20));
    assert(!cal->a.value && !cal->a.adc_q4 && cal->b.adc_q4 == shifted_b);
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_OK);
    assert(wm_session_boot(&s) == WM_STORE_OK);
    assert(cal->zero_q4 == 320 && cal->b.adc_q4 == shifted_b && cal->b.value == 5000);
    assert(capture(&s, WM_CURRENT, WM_POINT_ZERO, 0, 19));
    assert(cal->zero_q4 == 304 && cal->b.adc_q4 == shifted_b);
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_B));
    assert(capture(&s, WM_CURRENT, WM_POINT_ZERO_SHIFT, 0, 21));
    assert(cal->zero_q4 == 336 && !cal->a.value && !cal->b.value);
    assert(wm_convert_q4(curve, WM_ADC_Q4_MAX) == 160000);
}

static void test_clear_and_save(void)
{
    wm_session_t s;
    blank_boot(&s);
    assert(capture(&s, WM_VOLTAGE, WM_POINT_A, 12000, 900));
    assert(capture(&s, WM_CURRENT, WM_POINT_ZERO, 0, 100));
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_B));
    assert(capture(&s, WM_CURRENT, WM_POINT_A, 5000, 1100));
    assert(capture(&s, WM_CURRENT, WM_POINT_B, 10000, 1600));
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_OK);

    /* Cancel the first edit, then repeat it and persist only these changes. */
    const wm_channel_cal_t *current = &s.working.channel[WM_CURRENT];
    for (unsigned pass = 0; pass < 2; ++pass)
    {
        assert(current->has_zero && current->zero_q4 == 100 * 16);
        assert(current->a.value == 5000 && current->b.value == 10000);
        assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_B));
        assert(current->a.value == 5000 && !current->b.value && !current->b.adc_q4);
        assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_A));
        assert(current->has_zero && !current->a.value && !current->a.adc_q4);
        assert(wm_convert_q4(&s.curves.channel[WM_CURRENT], 100 * 16) == 0);
        assert(wm_convert_q4(&s.curves.channel[WM_CURRENT], WM_ADC_Q4_MAX) == 160000);
        assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_ZERO));
        assert(!current->has_zero && !current->zero_q4 && erases == 2);
        if (!pass)
        {
            assert(wm_session_cancel(&s) && !wm_session_calibration_dirty(&s));
        }
    }
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_OK);
    assert(wm_session_boot(&s) == WM_STORE_OK && erases == 4);
    assert(!current->has_zero && !current->zero_q4 && !current->a.value && !current->b.value);
    assert(wm_convert_q4(&s.curves.channel[WM_CURRENT], 819 * 16) == 32000);
    assert(s.working.channel[WM_VOLTAGE].a.value == 12000);
    assert(s.working.channel[WM_VOLTAGE].a.adc_q4 == 900 * 16);
}

// -----------------------------------------------------------------------------
// Busy, abort and invalid input
// -----------------------------------------------------------------------------

static void test_capture_rejection(void)
{
    wm_session_t s;
    blank_boot(&s);
    assert(!wm_capture_start(&s, WM_CHANNEL_COUNT, WM_POINT_ZERO, 0));
    assert(!wm_capture_start(&s, WM_CURRENT, WM_POINT_A, 0));
    assert(!wm_capture_start(&s, WM_CURRENT, WM_POINT_ZERO, 1));
    assert(!wm_session_stage_layout(&s, (wm_font_policy_t)4));
    assert(!wm_session_clear(&s, WM_CURRENT, (wm_point_t)-1));
    assert(!wm_session_clear(&s, (wm_channel_t)-1, WM_POINT_ZERO));
    assert(!wm_capture_finish(&s));

    uint16_t scan[] = {0, 1000, 600, 0, 0};
    assert(wm_capture_start(&s, WM_CURRENT, WM_POINT_A, 5000));
    for (unsigned i = 0; i < 952; ++i)
    {
        wm_capture_sample(&s, scan);
    }
    assert(!wm_capture_finish(&s) && s.capture.state == WM_CAPTURE_RUNNING);
    assert(!wm_capture_start(&s, WM_CURRENT, WM_POINT_A, 5000));
    assert(!wm_session_cancel(&s) && !wm_session_stage_layout(&s, WM_FONT_RANDOM));
    assert(!wm_session_clear(&s, WM_CURRENT, WM_POINT_A));
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_BUSY);
    assert(wm_session_write(&s, WM_DESTROY_SETTINGS) == WM_STORE_BUSY);
    wm_capture_abort(&s); /* acquisition gap */
    assert(!wm_capture_finish(&s) && !wm_session_calibration_dirty(&s));

    assert(wm_capture_start(&s, WM_VOLTAGE, WM_POINT_A, 12000));
    for (unsigned i = 0; i < 953; ++i)
    {
        wm_capture_sample(&s, scan);
    }
    wm_capture_abort(&s); /* USB loss before accepting the result */
    assert(!wm_capture_finish(&s) && !wm_session_calibration_dirty(&s));
    assert(!capture(&s, WM_CURRENT, WM_POINT_A, 5000, 4095));
    assert(!capture(&s, WM_CURRENT, WM_POINT_A, UINT32_MAX, 1));
    assert(!capture(&s, WM_CURRENT, WM_POINT_A, 5000, 0));
    assert(!wm_session_calibration_dirty(&s));
    assert(!capture(&s, WM_CURRENT, WM_POINT_A, 5000, 1100)); /* Conflicts with default B. */
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_B));
    assert(capture(&s, WM_CURRENT, WM_POINT_A, 5000, 1100));
    assert(!capture(&s, WM_CURRENT, WM_POINT_B, 10000, 1100));
    assert(!capture(&s, WM_CURRENT, WM_POINT_B, 4999, 1600));
    assert(!capture(&s, WM_CURRENT, WM_POINT_ZERO, 0, 1101));
    assert(wm_convert_q4(&s.curves.channel[WM_CURRENT], 1100 * 16) == 5000);
    assert(!s.working.channel[WM_CURRENT].b.value && s.working.channel[WM_CURRENT].has_zero);
    assert(s.working.channel[WM_CURRENT].zero_q4 == s.store.committed.channel[WM_CURRENT].zero_q4);
    assert(erases == 0);
}

// -----------------------------------------------------------------------------
// Meter and persistence integration
// -----------------------------------------------------------------------------

static void test_preview_charge(void)
{
    wm_session_t s;
    wm_model_t model;
    blank_boot(&s);
    /* Start from a saved nominal curve for the exact charge arithmetic. */
    assert(wm_store_save(&s.store, &(wm_settings_t){.font_policy = WM_FONT_SMALL}) == WM_STORE_OK);
    assert(wm_session_boot(&s) == WM_STORE_OK);
    wm_model_init(&model, &s.curves, 0);
    const uint16_t scan[] = {0, 1536, 819, 0, 0};
    wm_log_window_t window;
    wm_log_start(&model);
    assert(wm_model_scan(&model, scan, 0));
    assert(wm_log_close(&model, 1, 0, &window));
    assert(wm_log_values(&window, WM_CURRENT).mean == 32000);
    assert(wm_live_values(&model.latest).power_mw == 636000);
    wm_log_stop(&model);

    assert(wm_capture_start(&s, WM_CURRENT, WM_POINT_A, 12000));
    for (unsigned n = 1; n <= 953; ++n)
    {
        assert(wm_model_scan(&model, scan, n * 105 / 1000));
        wm_capture_sample(&s, scan);
    }
    assert(wm_capture_finish(&s) && model.latest.history.writes == 4);
    assert(wm_live_values(&model.latest).current_ma == 32000);
    wm_model_apply(&model, &s.curves);
    assert(wm_model_scan(&model, scan, 100));
    assert(wm_live_values(&model.latest).current_ma == 12000);
    assert(wm_session_cancel(&s));
    wm_model_apply(&model, &s.curves);
    assert(wm_model_scan(&model, scan, 100));
    assert(model.latest.revision == 2 && wm_live_values(&model.latest).current_ma == 32000);
    assert(model.latest.charge_ma_us == (955ULL * 32000 + 12000) * 105);
}

static void test_interrupted_edit(void)
{
    wm_session_t s;
    blank_boot(&s);
    assert(wm_session_write(&s, WM_SAVE_LAYOUT) == WM_STORE_OK);
    assert(wm_session_clear(&s, WM_CURRENT, WM_POINT_B));
    assert(capture(&s, WM_CURRENT, WM_POINT_A, 5000, 1100));
    fail_write = WM_SETTINGS_BACKUP_ADDRESS;
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_DEGRADED);
    assert(wm_session_calibration_dirty(&s));
    assert(wm_session_stage_layout(&s, WM_FONT_RANDOM));
    fail_write = WM_SETTINGS_MAIN_ADDRESS;
    assert(wm_session_write(&s, WM_SAVE_CALIBRATION) == WM_STORE_DEGRADED);
    assert(!wm_session_calibration_dirty(&s)); /* New backup was durable. */
    fail_write = 0;
    assert(wm_session_cancel(&s) && s.working.channel[WM_CURRENT].a.value == 5000);
    assert(wm_session_write(&s, WM_SAVE_LAYOUT) == WM_STORE_OK);
    assert(wm_session_boot(&s) == WM_STORE_OK);
    assert(s.working.font_policy == WM_FONT_RANDOM && s.working.channel[WM_CURRENT].a.value == 5000);
}

// -----------------------------------------------------------------------------
// Test fixtures
// -----------------------------------------------------------------------------

static void blank_boot(wm_session_t *s)
{
    memset(pages, 0xff, sizeof(pages));
    erases = 0;
    assert(wm_session_boot(s) == WM_STORE_OK && !s->store.has_record && !erases);
}

static bool capture(wm_session_t *s, wm_channel_t channel, wm_point_t point,
                    uint32_t value, uint16_t code)
{
    assert(wm_capture_start(s, channel, point, value));
    uint16_t scan[] = {0, 0, 0, 0, 0};
    scan[channel == WM_CURRENT ? WM_RANK_CURRENT : WM_RANK_VOLTAGE] = code;
    for (unsigned i = 0; i < 953; ++i)
    {
        wm_capture_sample(s, scan);
    }
    return wm_capture_finish(s);
}

static uint8_t *lookup(uint32_t address)
{
    assert(address == WM_SETTINGS_MAIN_ADDRESS || address == WM_SETTINGS_BACKUP_ADDRESS);
    return pages[address == WM_SETTINGS_BACKUP_ADDRESS];
}

const uint8_t *wm_settings_factory_record(void)
{
    return NULL;
}

const uint8_t *wm_settings_flash_page(uint32_t address)
{
    return lookup(address);
}

bool wm_settings_flash_erase(uint32_t address)
{
    ++erases;
    memset(lookup(address), 0xff, WM_SETTINGS_PAGE_SIZE);
    return true;
}

bool wm_settings_flash_write(uint32_t address, const uint8_t *page)
{
    wm_settings_flash_erase(address);
    if (address == fail_write)
    {
        return false;
    }
    memcpy(lookup(address), page, WM_SETTINGS_PAGE_SIZE);
    return true;
}
