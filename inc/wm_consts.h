#ifndef WM150_CONSTS_H
#define WM150_CONSTS_H

/* Sampling, display history and servo timings used by the stock application. */
#define WM_HISTORY_LENGTH         500U
#define WM_PULSE_MIN_US          1000U
#define WM_PULSE_MAX_US          2000U
#define WM_PULSE_GUARD_US        1100U
#define WM_ADC_FULL_SCALE        4095U
#define WM_ADC_WINDOW              64U
#define WM_ADC_SUM_MAX           (WM_ADC_FULL_SCALE * WM_ADC_WINDOW)
#define WM_KNOB_MIN_SPAN         2000U

#endif /* WM150_CONSTS_H */
