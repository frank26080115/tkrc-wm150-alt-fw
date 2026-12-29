/* Validated ADC calibration for metering, plot history and logging. */
#ifndef WM150_METER_CURVE_H
#define WM150_METER_CURVE_H

#include "meter_types.h"

/* Segment 0 starts at (zero_q4, 0). A nonzero second span selects a
 * second segment starting at the end of the first. Keep exact ratios
 * for conversion of arbitrary logging windows in the foreground. */
typedef struct
{
    uint64_t slope_q32[2];
    uint32_t rise[2]; /* mA or mV */
    uint16_t span_q4[2];
    uint16_t zero_q4;
} wm_curve_t;

typedef struct
{
    wm_curve_t channel[WM_CHANNEL_COUNT];
} wm_curves_t;

/* Mode selects HOW a point was sampled. For example, a single 5 A
 * reference at point B has a meter count and two fast counts. Keep
 * this order because advance_calibration() steps through it with ++
 * and uses mode - WM_CAL_LOW as the index into the two fast slots. */
typedef enum
{
    WM_CAL_METER, /* Normal five-channel scan */
    WM_CAL_LOW,   /* Voltage and current at 10 kHz */
    WM_CAL_HIGH,  /* Voltage and current at 100 kHz */
    WM_CAL_COUNT  /* End of the list. Also used while restoring the meter. */
} wm_cal_mode_t;
wm_channel_cal_t wm_calibration_points(const wm_settings_t* settings, wm_channel_t channel, wm_cal_mode_t mode);
bool             wm_has_fast_calibration(const wm_settings_t* settings);

/* Foreground only. On failure leave out unchanged. Pass NULL to validate only. */
bool wm_curves_prepare(wm_curves_t* out, const wm_settings_t* settings);

/* Both conversions round to nearest mA or mV, ties up. Invalid ADC inputs
 * return zero. Callers must handle missing history or invalid windows first. */
uint32_t wm_convert_q4(const wm_curve_t* curve, uint16_t adc_q4);
uint32_t wm_convert_mean(const wm_curve_t* curve, uint32_t sum, uint32_t count);

/* Foreground power from calibrated values, truncated to whole mW. */
uint32_t wm_power_mw(uint32_t mv, uint32_t ma);

#endif /* WM150_METER_CURVE_H */
