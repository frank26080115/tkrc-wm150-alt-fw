#ifndef WM150_MIDDLE_ADC_H
#define WM150_MIDDLE_ADC_H

/* ADC0 continuous scan. Return sums over the last 64 scans, except for the knob. */
#include "wm_common.h"

void setup_adc0_scan(void);
/* Pack the first five raw LSBs into bits 0..4 in rank order. */
bool adc_start_scan_dma(uint8_t *boot_seed);
bool adc_scan_healthy(void);
uint32_t current_adc_sum(void);
uint32_t voltage_adc_sum(void);
uint32_t auxiliary_adc_sum(void);
uint16_t average_pulse_control_adc(void);

#endif /* WM150_MIDDLE_ADC_H */
