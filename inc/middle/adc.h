#ifndef WM150_MIDDLE_ADC_H
#define WM150_MIDDLE_ADC_H

/* Continuous meter scans and timer-triggered PC streaming on ADC0. */
#include <stdbool.h>
#include <stdint.h>

/* Start at rank one in the first half. Requires a running millisecond tick
 * and enabled interrupts. Success means armed, before the first completion. */
bool adc_start(bool fast);
/* Discard partial results. Safe from either callback or the foreground. */
void adc_stop(void);

/* Runtime callbacks run with interrupts masked. The buffer is valid until
 * return. Count is halfwords, five meter ranks or WM_FAST_DMA_WORDS
 * interleaved voltage/current codes from a complete fast DMA half.
 * The fault callback must stop acquisition before scheduling recovery. */
void runtime_scan_isr(const uint16_t *scan, unsigned count);
void runtime_adc_fault_isr(void);

#endif /* WM150_MIDDLE_ADC_H */
