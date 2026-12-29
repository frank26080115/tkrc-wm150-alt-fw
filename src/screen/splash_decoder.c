/*
 * A splash image stores a small table of colors and a compressed list of which color to use
 * for each pixel. This file checks the image description and expands the pixels into a single
 * reusable row, doubling smaller images to fit the display. The caller supplies the function
 * that receives each row, so the application and bootloader can share the decoder even though
 * they drive the LCD differently.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "screen/splash_decoder.h"

// -----------------------------------------------------------------------------
// Record layout and storage
// -----------------------------------------------------------------------------

#define PREFIX_BYTES 8U /* LE32 length, LE16 width, U8 height, U8 index bits */

static uint16_t row[WM_SPLASH_WIDTH];

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static bool valid_record(const wm_splash_asset_t* asset, unsigned header, unsigned bits, unsigned expected);

// -----------------------------------------------------------------------------
// Row streaming
// -----------------------------------------------------------------------------

bool splash_decode(const wm_splash_asset_t* asset, splash_row_writer_t write_row)
{
    if (!asset || !asset->bytes || !write_row || asset->size < PREFIX_BYTES)
    {
        return false;
    }

    const uint8_t* bytes         = asset->bytes;
    const unsigned width         = bytes[4] | ((unsigned)bytes[5] << 8);
    const unsigned height        = bytes[6];
    const unsigned bits          = bytes[7];
    const bool     double_pixels = width == WM_SPLASH_WIDTH / 2 && height == WM_SPLASH_HEIGHT / 2;
    if ((!double_pixels && (width != WM_SPLASH_WIDTH || height != WM_SPLASH_HEIGHT)) || (bits != 2 && bits != 3))
    {
        return false;
    }

    const unsigned colors = 1U << bits;
    const unsigned header = PREFIX_BYTES + 2U * colors;
    /* Check the total pixel count before sending the first row. A malformed image
     * discovered halfway through drawing would leave part of the previous screen
     * visible. */
    if (!valid_record(asset, header, bits, width * height))
    {
        return false;
    }

    uint16_t palette[8];
    for (unsigned i = 0; i < colors; ++i)
    {
        unsigned offset = PREFIX_BYTES + 2 * i;
        palette[i]      = bytes[offset] | ((uint16_t)bytes[offset + 1] << 8);
    }

    unsigned x = 0;
    for (size_t pos = header; pos < asset->size; ++pos)
    {
        /* A run is a group of consecutive pixels of one color. The low two or
         * three bits select the color. The remaining bits store length minus one
         * so even a zero length field draws one pixel. */
        uint8_t  run    = bytes[pos];
        uint16_t color  = palette[run & (colors - 1U)];
        unsigned length = (run >> bits) + 1U;
        for (unsigned i = 0; i < length; ++i)
        {
            row[x++] = color;
            if (double_pixels)
            {
                row[x++] = color;
            }
            if (x == WM_SPLASH_WIDTH)
            {
                write_row(row);
                if (double_pixels)
                {
                    write_row(row);
                }
                x = 0; /* The same run may continue on the next line. */
            }
        }
    }
    return true;
}

// -----------------------------------------------------------------------------
// Validation
// -----------------------------------------------------------------------------

static bool valid_record(const wm_splash_asset_t* asset, unsigned header, unsigned bits, unsigned expected)
{
    if (asset->size < header || asset->size > header + expected)
    {
        return false;
    }

    /* The generated array size bounds every read, even if the header is corrupt. */
    const uint8_t* bytes = asset->bytes;
    uint32_t declared = bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    if (declared != asset->size)
    {
        return false;
    }

    /* Each byte adds 1..64 source pixels. The size bound prevents overflow. */
    uint32_t pixels = 0;
    for (size_t pos = header; pos < asset->size; ++pos)
    {
        pixels += (bytes[pos] >> bits) + 1U;
    }
    return pixels == expected;
}
