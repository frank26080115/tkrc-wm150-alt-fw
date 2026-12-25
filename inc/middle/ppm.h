#ifndef WM150_MIDDLE_PPM_H
#define WM150_MIDDLE_PPM_H

/* Single-channel 50 Hz servo output. Setup leaves the timer stopped until
 * startup checks are complete. Pulse widths are in microseconds. */
#include "wm_common.h"

void setup_pulse_timer0(void);
void start_pulse_pwm(void);
void set_pulse_width_us(uint16_t width_us);

#endif /* WM150_MIDDLE_PPM_H */
