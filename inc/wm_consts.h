#ifndef WM150_CONSTS_H
#define WM150_CONSTS_H

#include "wm_config.h"

/* Right-aligned 12-bit conversions on both ADCs. */
#define WM_ADC_FULL_SCALE        4095U

/* At 12 MHz the short conversion takes 54 clocks, the long one 84.
 * Sequential current sampling starts one conversion after voltage. */
#define WM_FAST_DEFAULT_HZ           (WM_FAST_200KHZ ? 200000U : WM_FAST_100KHZ ? 100000U : 50000U)
#define WM_FAST_DEFAULT_PAIR_US      (1000000U / WM_FAST_DEFAULT_HZ)
#define WM_FAST_SHORT_SAMPLE(hz)     ((hz) > (WM_FAST_DUAL_ADC ? 100000U : 50000U))
#define WM_FAST_CONVERSION_NS(hz)    (WM_FAST_SHORT_SAMPLE(hz) ? 4500U : 7000U)
#define WM_FAST_CURRENT_DELAY_NS(hz) (WM_FAST_DUAL_ADC ? 0U : WM_FAST_CONVERSION_NS(hz))

/* Measured endpoints for the PC receiver's frequency interpolation. */
#define WM_CAL_LOW_HZ            10000U
#define WM_CAL_HIGH_HZ          100000U

/* One short USB packet per completed half. WORDS always counts 16-bit
 * codes passed to the runtime, even for packed 32-bit DMA transfers. */
#define WM_FAST_BATCH_PAIRS      15U
#define WM_FAST_DMA_WORDS        (2U * WM_FAST_BATCH_PAIRS)

#endif /* WM150_CONSTS_H */
