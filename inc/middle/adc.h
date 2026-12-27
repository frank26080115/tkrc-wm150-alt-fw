#ifndef WM150_MIDDLE_ADC_H
#define WM150_MIDDLE_ADC_H

/* Continuous ADC0 acquisition, one complete scan per DMA interrupt. */
#include <stdbool.h>
#include <stdint.h>

/* Start at rank one in the first half. Requires a running millisecond tick
 * and enabled interrupts. Success means armed, before the first completion. */
bool adc_start(bool fast);
/* Discard partial results. Safe from either callback or the foreground. */
void adc_stop(void);

/* Runtime callbacks run with interrupts masked. The scan is valid until
 * return, with five meter ranks or two raw codes (voltage then current).
 * The fault callback must stop acquisition before scheduling recovery. */
void runtime_scan_isr(const uint16_t *scan, unsigned count);
void runtime_adc_fault_isr(void);

#endif /* WM150_MIDDLE_ADC_H */
