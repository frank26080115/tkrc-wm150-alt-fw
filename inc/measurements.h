#ifndef WM150_MEASUREMENTS_H
#define WM150_MEASUREMENTS_H

/* Measurement state and conversions. All inputs are in ADC counts, mV or ms. */
#include "wm_types.h"

typedef struct
{
    wm_measurements_t reading;
    float estimate_ma;
    float covariance;
    uint32_t remainder_ma_ms;
    uint32_t remainder_mw_ms;
    uint8_t filter_ticks;
} wm_meter_t;

typedef struct
{
    bool active;
    uint8_t count;
} wm_voltage_alert_t;

void initialize_current_filter(wm_meter_t *meter, uint32_t initial_ma, uint16_t pulse_us);
void sample_measurements(wm_meter_t *meter, uint32_t current_ma, uint16_t pulse_us);
bool release_startup_guard(wm_measurements_t *reading);
bool update_voltage_alert(wm_voltage_alert_t *alert, uint32_t voltage_mv,
                          uint32_t auxiliary_mv, uint16_t threshold_mv);

uint32_t read_calibrated_current_ma(uint32_t sum, const wm_calibration_t *cal);
uint16_t pulse_width_from_adc_us(uint16_t average, const wm_calibration_t *cal);
uint32_t voltage_from_adc_mv(uint32_t sum);
uint32_t auxiliary_from_adc_mv(uint32_t sum);

#endif /* WM150_MEASUREMENTS_H */
