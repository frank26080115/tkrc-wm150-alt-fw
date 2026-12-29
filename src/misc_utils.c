/*
 * The LCD expects each pixel to fit in 16 bits, with five bits for red, six for green and five
 * for blue. This format is called RGB565. The helpers here take colors supplied as separate
 * red, green and blue values or as one packed number and put the bits in the order the display
 * expects.
 */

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
    return rgb888_to_rgb565((uint8_t)packed_bgr, (uint8_t)(packed_bgr >> 8), (uint8_t)(packed_bgr >> 16));
}
