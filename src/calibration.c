/* WM150 factory sequence from 0x0800D4E4. A completed run waits for restart. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "calibration.h"

#include "drawing.h"
#include "lcd.h"
#include "middle/adc.h"
#include "middle/flash.h"
#include "sys_utils.h"

#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Configuration and types
// -----------------------------------------------------------------------------

enum
{
    CAL_ZERO = 0x11,
    CAL_5A = 0x22,
    CAL_10A = 0x33,
    CAL_KNOB = 0x44,
    CAL_COMPLETE = 0x55
};

typedef struct
{
    uint32_t sum;
    uint32_t minimum;
    uint32_t maximum;
} batch_t;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static bool run_factory_calibration(wm_calibration_t *cal, const uint16_t id[4]);
static bool calibrate_current_zero(wm_calibration_t *cal);
static bool calibrate_current_reference(wm_calibration_t *cal, unsigned reference_ma);
static bool calibrate_pulse_control_range(wm_calibration_t *cal);
static uint32_t trimmed_samples(uint32_t interval_ms, uint32_t *voltage);
static bool can_resume(const wm_calibration_t *cal);
static bool valid_current_points(const wm_calibration_t *cal);
static bool valid_knob_range(const wm_calibration_t *cal);
static void add_sample(batch_t *batch, uint32_t sample);
static void play_step_tones(unsigned count);
static void draw_step(int y, unsigned step, const char *label, unsigned value);
static bool calibration_error(const char *message);

// -----------------------------------------------------------------------------
// Main flow
// -----------------------------------------------------------------------------

bool start_sampling_and_load_calibration(wm_calibration_t *cal)
{
    if (!adc_start_scan_dma())
    {
        return calibration_error("ADC startup failed");
    }

    uint16_t id[4];
    read_calibration_id(id);
    if (!load_factory_calibration(cal))
    {
        cal->stage = CAL_ZERO;
    }
    else if (memcmp(cal->board_id, id, sizeof(id)) == 0)
    {
        if (valid_current_points(cal) && valid_knob_range(cal))
        {
            return true;
        }
        return calibration_error("Invalid calibration");
    }

    /* Never replace an unknown record or a finished unit's calibration. */
    if (!can_resume(cal))
    {
        return calibration_error("Check calibration record");
    }
    lcd_clear(0);
    if (!run_factory_calibration(cal, id))
    {
        return calibration_error("Calibration failed");
    }

    lcd_draw_text_8x16(10, 200, "step 8:", 0xFFFF, 0);
    lcd_draw_text_8x16(20, 220, "write done", 0xFFFF, 0);
    return false;  /* Do not run the meter until the next boot. */
}

static bool run_factory_calibration(wm_calibration_t *cal, const uint16_t id[4])
{
    while (cal->stage != CAL_COMPLETE)
    {
        if (!adc_scan_healthy())
        {
            return false;
        }
        unsigned tone;
        switch (cal->stage)
        {
        case CAL_ZERO:
            tone = 1;
            play_step_tones(tone);
            if (!calibrate_current_zero(cal))
            {
                continue;
            }
            cal->stage = CAL_5A;
            break;

        case CAL_5A:
        case CAL_10A:
            tone = cal->stage == CAL_5A ? 2U : 3U;
            play_step_tones(tone);
            if (!calibrate_current_reference(cal, cal->stage == CAL_5A ? 5000U : 10000U))
            {
                continue;
            }
            cal->stage = cal->stage == CAL_5A ? CAL_10A : CAL_KNOB;
            break;

        case CAL_KNOB:
            tone = 4;
            if (!calibrate_pulse_control_range(cal))
            {
                return false;
            }
            cal->upper_span = cal->current_10a - cal->current_5a;
            cal->upper_intercept = 5000 - (int32_t)(cal->current_5a * 5000U / cal->upper_span);
            memcpy(cal->board_id, id, sizeof(cal->board_id));
            cal->stage = CAL_COMPLETE;
            delay_ms(100);
            break;

        default:
            return false;
        }

        if (!adc_scan_healthy() || !save_factory_calibration(cal))
        {
            return false;
        }
        schedule_alert_tone(tone);
        delay_ms(1000);
        stop_alert_tone();
    }
    return true;
}

// -----------------------------------------------------------------------------
// Calibration steps
// -----------------------------------------------------------------------------

static bool calibrate_current_zero(wm_calibration_t *cal)
{
    uint32_t zero = trimmed_samples(7, NULL);
    draw_step(0, 1, "ad", zero);
    if (zero >= 20000U)
    {
        return false;
    }
    cal->current_zero = zero;
    return true;
}

static bool calibrate_current_reference(wm_calibration_t *cal, unsigned reference_ma)
{
    bool first = reference_ma == 5000U;
    unsigned interval = first ? 3U : 7U;
    unsigned step = first ? 2U : 4U;
    int y = first ? 40 : 80;
    uint32_t voltage = 0;
    uint32_t sum = trimmed_samples(interval, first ? &voltage : NULL);

    /* The approximate conversion is used only to recognize the test load.
     * Voltage at 5 A is recorded, but does not set the voltage scale. */
    uint32_t delta = sum > cal->current_zero ? sum - cal->current_zero : 0U;
    unsigned estimate = ((delta * 9375U / 130U) * 25U) >> 11;
    draw_step(y, step, "cur", estimate);
    if (first ? (estimate <= 4000U || estimate >= 6500U)
              : (estimate <= 8000U || estimate >= 12000U || sum <= cal->current_5a))
    {
        return false;
    }

    /* Check repeatability using the absolute sums, as in the stock routine. */
    delay_ms(1000);
    unsigned check = trimmed_samples(interval, NULL) * reference_ma / sum;
    draw_step(y + 20, step + 1U, "cur", check);
    if (check + 4U < reference_ma || check > reference_ma + 4U)
    {
        return false;
    }
    if (first)
    {
        cal->current_5a = sum;
        cal->voltage_at_5a = voltage;
    }
    else
    {
        cal->current_10a = sum;
    }
    return true;
}

static bool calibrate_pulse_control_range(wm_calibration_t *cal)
{
    uint16_t minimum = UINT16_MAX, maximum = 0, previous = 0;
    unsigned stable = 0, cycle = 0;
    while (adc_scan_healthy())
    {
        cycle = (cycle + 1U) % 10U;
        if (cycle < 4U)
        {
            start_notification_tones(4);
        }
        delay_ms(100);
        uint16_t knob = average_pulse_control_adc();
        if (knob < minimum)
        {
            minimum = knob;
        }
        if (knob > maximum)
        {
            maximum = knob;
        }

        char text[24];
        snprintf(text, sizeof(text), "min:%4u max:%4u", (unsigned)minimum, (unsigned)maximum);
        lcd_draw_text_8x16(10, 120, "step 5:", 0xFFFF, 0);
        lcd_draw_text_8x16(80, 120, text, 0xFFFF, 0);
        int difference = (int)knob - previous;
        previous = knob;
        if (maximum > minimum + WM_KNOB_MIN_SPAN && difference > -100 && difference < 100)
        {
            if (++stable >= 32U)
            {
                cal->knob_min = minimum;
                cal->knob_max = maximum;
                return true;
            }
        }
        else
        {
            stable = 0;
        }
    }
    return false;
}

// -----------------------------------------------------------------------------
// Sampling and record validation
// -----------------------------------------------------------------------------

static uint32_t trimmed_samples(uint32_t interval_ms, uint32_t *voltage)
{
    batch_t current = {.minimum = UINT32_MAX};
    batch_t volts = {.minimum = UINT32_MAX};
    for (unsigned i = 0; i < 10U; ++i)
    {
        add_sample(&current, current_adc_sum());
        if (voltage != NULL)
        {
            add_sample(&volts, voltage_adc_sum());
        }
        delay_ms(interval_ms);
    }
    if (voltage != NULL)
    {
        *voltage = (volts.sum - volts.minimum - volts.maximum) / 8U;
    }
    return (current.sum - current.minimum - current.maximum) / 8U;
}

static bool can_resume(const wm_calibration_t *cal)
{
    /* The factory code only fills these fields at the final commit. */
    for (unsigned i = 0; i < 4; ++i)
    {
        if (cal->board_id[i] != UINT16_MAX)
        {
            return false;
        }
    }
    switch (cal->stage)
    {
    case CAL_ZERO:
        return true;
    case CAL_5A:
        return cal->current_zero < 20000U;
    case CAL_10A:
        return cal->current_zero < 20000U && cal->current_zero < cal->current_5a &&
               cal->current_5a <= WM_ADC_SUM_MAX;
    case CAL_KNOB:
        return valid_current_points(cal);
    default:
        return false;
    }
}

static bool valid_current_points(const wm_calibration_t *cal)
{
    return cal->current_zero < cal->current_5a && cal->current_5a < cal->current_10a &&
           cal->current_10a <= WM_ADC_SUM_MAX;
}

static bool valid_knob_range(const wm_calibration_t *cal)
{
    return cal->knob_max > cal->knob_min + WM_KNOB_MIN_SPAN &&
           cal->knob_max <= WM_ADC_FULL_SCALE;
}

// -----------------------------------------------------------------------------
// Small helpers
// -----------------------------------------------------------------------------

static void add_sample(batch_t *batch, uint32_t sample)
{
    batch->sum += sample;
    if (sample < batch->minimum)
    {
        batch->minimum = sample;
    }
    if (sample > batch->maximum)
    {
        batch->maximum = sample;
    }
}

static void play_step_tones(unsigned count)
{
    for (unsigned i = 1; i <= count; ++i)
    {
        start_notification_tones(count);
        delay_ms(i == count ? 1000U - (count - 1U) * 100U : 100U);
    }
}

static void draw_step(int y, unsigned step, const char *label, unsigned value)
{
    char text[24];
    snprintf(text, sizeof(text), "step %u:", step);
    lcd_draw_text_8x16(10, y, text, 0xFFFF, 0);
    snprintf(text, sizeof(text), "%s: %5u", label, value);
    lcd_draw_text_8x16(y == 0 ? 20 : 80, y == 0 ? 20 : y, text, 0xFFFF, 0);
}

static bool calibration_error(const char *message)
{
    lcd_clear(0);
    lcd_draw_text_8x16(10, 100, message, 0xFFFF, 0);
    return false;
}
