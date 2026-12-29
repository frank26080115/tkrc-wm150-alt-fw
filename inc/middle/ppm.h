#ifndef WM150_MIDDLE_PPM_H
#define WM150_MIDDLE_PPM_H

/* PA8 servo output. The runtime serializes updates. The foreground
 * can read status even when scans have stopped. */
#include <stdbool.h>
#include <stdint.h>

typedef struct
{
    uint16_t width_us;      /* Last command, zero when disabled. */
    uint16_t low_q4;        /* Learned PB0 endpoints in ADC counts x 16. */
    uint16_t high_q4;
    bool active;           /* Both flags clear while waiting for PA8 or paused. */
    bool fault;            /* Latched until reboot. */
} ppm_status_t;

/* Boot only. Sample PA8 as a pulled-down input until released for 20 ms. */
void setup_pulse_timer0(void);

/* Supply the filtered PB0 position on each normal scan. Omitting calls
 * during a flash pause or in fast mode holds the last pulse and endpoints. */
void ppm_sample(uint16_t knob_q4);
void ppm_scan_gap(void);  /* Discard a partial release check across a flash pause. */
/* Mask interrupts for each call. Let an in-progress pulse finish (up to
 * 2.1 ms), then suppress pulses and knob updates until scans resume. */
void ppm_pause(void);
/* Refresh knob control before the first rollover. Preserve a manual override. */
void ppm_resume(uint16_t knob_q4);
/* Set 900..2100 us or resume the current filtered knob position if negative. */
bool ppm_override(int32_t width_us, uint16_t knob_q4);
void ppm_fault(void);      /* Disable output until reboot. */
ppm_status_t ppm_status(void);

#endif /* WM150_MIDDLE_PPM_H */
