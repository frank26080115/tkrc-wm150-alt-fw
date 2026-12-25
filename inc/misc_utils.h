#ifndef WM150_MISC_UTILS_H
#define WM150_MISC_UTILS_H

/* Color conversions shared by the screen renderers. */
#include "wm_common.h"

uint16_t rgb888_to_rgb565(uint8_t red, uint8_t green, uint8_t blue);
uint16_t packed_bgr_to_rgb565(uint32_t packed_bgr);

#endif /* WM150_MISC_UTILS_H */
