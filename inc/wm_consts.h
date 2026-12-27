#ifndef WM150_CONSTS_H
#define WM150_CONSTS_H

#include "wm_config.h"

/* ADC0 right-aligned 12-bit conversion. */
#define WM_ADC_FULL_SCALE        4095U

/* Fast DMA delivers exactly one short USB packet per completed half. */
#define WM_FAST_PAIR_US          (WM_FAST_100KHZ ? 10U : 20U)
#define WM_FAST_BATCH_PAIRS      15U
#define WM_FAST_DMA_WORDS        (2U * WM_FAST_BATCH_PAIRS)

#endif /* WM150_CONSTS_H */
