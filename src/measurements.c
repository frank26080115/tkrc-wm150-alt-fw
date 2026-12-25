/* WM150 sampling, calibrated conversions and the values shown on the meter. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "measurements.h"

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------

#define FILTER_INTERVAL_MS      21U
#define KNOB_DEADBAND_COUNTS    16U
#define HOUR_MS            3600000U
#define AUX_THRESHOLD_MV      2000U
#define ALERT_HYSTERESIS_MV    300U
#define ALERT_DEBOUNCE_SAMPLES  22U

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static uint32_t update_current_filter(wm_meter_t *meter, uint32_t measurement);
static uint32_t power_mw(uint32_t mv, uint32_t ma);
static void accumulate(uint32_t sample, uint32_t *remainder, uint32_t *hours);

// -----------------------------------------------------------------------------
// Sampling
// -----------------------------------------------------------------------------

void initialize_current_filter(wm_meter_t *meter, uint32_t initial_ma, uint16_t pulse_us)
{
    meter->estimate_ma = (float)initial_ma;
    meter->covariance = 20.0f;
    meter->reading.current_ma = initial_ma;
    meter->reading.pulse_width_us = pulse_us;
    meter->reading.startup_guard = pulse_us > WM_PULSE_GUARD_US;
}

/* SysTick tail at 0x0800EEE0. Integrate raw samples every ms. The display
 * filter and the 500-element history advance only on every 21st tick. */
void sample_measurements(wm_meter_t *meter, uint32_t current_ma, uint16_t pulse_us)
{
    wm_measurements_t *m = &meter->reading;
    accumulate(current_ma, &meter->remainder_ma_ms, &m->capacity_mah);
    accumulate(power_mw(m->voltage_mv, current_ma), &meter->remainder_mw_ms, &m->energy_mwh);

    if (pulse_us > m->pulse_width_us + 2U || m->pulse_width_us > pulse_us + 2U ||
        pulse_us == WM_PULSE_MIN_US || pulse_us == WM_PULSE_MAX_US)
    {
        m->pulse_width_us = pulse_us;
    }

    if (m->startup_guard || ++meter->filter_ticks < FILTER_INTERVAL_MS)
    {
        return;
    }
    meter->filter_ticks = 0;
    m->current_ma = update_current_filter(meter, current_ma);
    m->power_mw = power_mw(m->voltage_mv, m->current_ma);
    if (m->power_mw > m->peak_power_mw)
    {
        m->peak_power_mw = m->power_mw;
    }

    uint16_t deciamps = (uint16_t)(m->current_ma / 100U);
    m->history[m->history_index] = deciamps;
    m->history_index = (m->history_index + 1U) % WM_HISTORY_LENGTH;
    if (deciamps > m->peak_current_deciamps)
    {
        m->peak_current_deciamps = deciamps;
    }
}

/* Screen service at 0x0800F314 requests a full redraw on this transition. */
bool release_startup_guard(wm_measurements_t *reading)
{
    if (reading->startup_guard && reading->pulse_width_us < WM_PULSE_GUARD_US)
    {
        reading->startup_guard = false;
        return true;
    }
    return false;
}

bool update_voltage_alert(wm_voltage_alert_t *alert, uint32_t voltage_mv,
                          uint32_t auxiliary_mv, uint16_t threshold_mv)
{
    bool change = alert->active
        ? voltage_mv > threshold_mv + ALERT_HYSTERESIS_MV || auxiliary_mv > AUX_THRESHOLD_MV
        : voltage_mv < threshold_mv && auxiliary_mv < AUX_THRESHOLD_MV;

    if (!change)
    {
        alert->count = 0;
    }
    else if (++alert->count >= ALERT_DEBOUNCE_SAMPLES)
    {
        alert->active = !alert->active;
        alert->count = 0;
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------
// ADC conversions
// -----------------------------------------------------------------------------

uint32_t read_calibrated_current_ma(uint32_t sum, const wm_calibration_t *cal)
{
    if (sum <= cal->current_zero || cal->current_5a <= cal->current_zero ||
        cal->current_10a <= cal->current_5a)
    {
        return 0;
    }
    if (sum < cal->current_5a)
    {
        return (sum - cal->current_zero) * 5000U / (cal->current_5a - cal->current_zero);
    }
    /* Continue the upper segment beyond the last calibration point. */
    return 5000U + (sum - cal->current_5a) * 5000U / (cal->current_10a - cal->current_5a);
}

uint16_t pulse_width_from_adc_us(uint16_t average, const wm_calibration_t *cal)
{
    if (cal->knob_max <= cal->knob_min + KNOB_DEADBAND_COUNTS)
    {
        return WM_PULSE_MIN_US;
    }
    /* The stock code at 0x0800ED4E substitutes an ADC count of 2000
     * below the lower endpoint before applying the inverse mapping. */
    if (average < cal->knob_min)
    {
        average = 2000U;
    }
    uint32_t top = cal->knob_max - KNOB_DEADBAND_COUNTS;
    if (average >= top)
    {
        return WM_PULSE_MIN_US;
    }
    uint32_t span_us = WM_PULSE_MAX_US - WM_PULSE_MIN_US;
    uint32_t pulse = WM_PULSE_MIN_US + (top - average) * span_us / (top - cal->knob_min);
    return pulse > WM_PULSE_MAX_US ? WM_PULSE_MAX_US : (uint16_t)pulse;
}

uint32_t voltage_from_adc_mv(uint32_t sum)
{
    /* Keep the order of the integer roundings from 0x0800D71C. */
    return (((sum * 375U) >> 1) * 53U / 3U) >> 14;
}

uint32_t auxiliary_from_adc_mv(uint32_t sum)
{
    return (sum * 375U) >> 14;
}

// -----------------------------------------------------------------------------
// Filter and integration helpers
// -----------------------------------------------------------------------------

static uint32_t update_current_filter(wm_meter_t *meter, uint32_t measurement)
{
    /* Scalar Kalman filter with unit transition and observation coefficients. */
    float predicted = meter->covariance + 0.1f;
    float gain = predicted / (predicted + 1.0f);
    meter->estimate_ma += gain * ((float)measurement - meter->estimate_ma);
    meter->covariance = (1.0f - gain) * predicted;
    return (uint32_t)meter->estimate_ma;
}

static uint32_t power_mw(uint32_t mv, uint32_t ma)
{
    /* A 32-bit product wraps above 4294 W. */
    return (uint32_t)(((uint64_t)mv * ma) / 1000U);
}

static void accumulate(uint32_t sample, uint32_t *remainder, uint32_t *hours)
{
    /* One sample per millisecond. Keep fractional mAh / mWh as integer
     * remainders instead of calling the Keil double helpers on every tick. */
    *remainder += sample;
    if (*remainder >= HOUR_MS)
    {
        *hours += *remainder / HOUR_MS;
        *remainder %= HOUR_MS;
    }
}
