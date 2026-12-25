/* Color conversion for the WM150's RGB565 panel. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "misc_utils.h"

// -----------------------------------------------------------------------------
// Color conversion
// -----------------------------------------------------------------------------

uint16_t rgb888_to_rgb565(uint8_t red, uint8_t green, uint8_t blue)
{
    return (uint16_t)(((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3));
}

uint16_t packed_bgr_to_rgb565(uint32_t packed_bgr)
{
    return rgb888_to_rgb565((uint8_t)packed_bgr, (uint8_t)(packed_bgr >> 8),
                            (uint8_t)(packed_bgr >> 16));
}
