#ifndef WM150_TEST_PPM_HARDWARE_H
#define WM150_TEST_PPM_HARDWARE_H

/* Simulated GPIO and timer for the servo driver and runtime tests.
 * Advance the timer with TIMER_CNT(TIMER0) when simulating elapsed time. */
#include "wm_hardware.h"

extern unsigned ppm_mock_starts, ppm_mock_first_compare;
extern bool ppm_mock_fail_start;
extern bool ppm_mock_external_high;
void ppm_mock_reset(void);
void ppm_mock_advance(uint32_t us);
bool ppm_mock_low(void);
bool ppm_mock_input(void);

#endif /* WM150_TEST_PPM_HARDWARE_H */
