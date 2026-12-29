/*
 * Meter readings arrive as integers, but the screen needs text such as a voltage with a
 * decimal point. This file chooses which digits to show and works out how much space they need
 * in the selected font. For each row being drawn it reads the matching strip of the letters
 * and numbers from the font data and colors the pixels in that row.
 */

// -----------------------------------------------------------------------------
// Includes and function prototypes
// -----------------------------------------------------------------------------

#include "screen/display_text.h"

#include "meter_model.h"

#include <string.h>

static const wm_mask_glyph_t* find_glyph(const wm_mask_font_t* font, char code);
static int                    mask_scale(const wm_mask_font_t* font);
static char*                  decimal(char* out, uint32_t tenths);
static uint32_t               rounded(uint32_t value, uint32_t divisor);
static char*                  digits(char* out, uint64_t value, unsigned minimum);

// -----------------------------------------------------------------------------
// Proportional glyph masks on a black background
// -----------------------------------------------------------------------------

void display_mask_row(uint16_t*             pixels,
                      unsigned              width,
                      int                   x,
                      int                   row,
                      const wm_mask_font_t* font,
                      const char*           text,
                      unsigned              count,
                      const uint16_t        shades[WM_MASK_LEVELS])
{
    int scale = mask_scale(font);
    for (unsigned i = 0; i < count; ++i)
    {
        const wm_mask_glyph_t* g = find_glyph(font, text[i]);
        if (!g)
        {
            continue;
        }
        /* Convert the requested screen row into a row within this character. A row
         * above the character becomes a large unsigned value, so the height check
         * skips both the space above and the space below. */
        unsigned y = row - g->top * scale;
        if (y < (unsigned)(g->height * scale))
        {
            const uint8_t* mask = font->pixels + g->offset;
            unsigned       p    = (y / scale) * g->width;
            int            left = x + g->left * scale;
            for (int col = 0; col < g->width * scale; col += scale, ++p)
            {
#if WM_COMPACT_FONTS
                if (!(mask[p / 8] & (0x80U >> (p % 8))))
                {
                    continue;
                }
                int start = left + col;
                for (int dx = 0; dx < scale; ++dx)
                {
                    if ((unsigned)(start + dx) < width)
                    {
                        pixels[start + dx] = shades[1];
                    }
                }
#else
                /* Two pixels share a byte. The upper four bits describe the first
                 * pixel and the lower four describe the next. Each selects one of
                 * 16 shades of the text color. */
                uint8_t alpha = (p & 1U) ? mask[p / 2] & 15U : mask[p / 2] >> 4;
                if (alpha && (unsigned)(left + col) < width)
                {
                    pixels[left + col] = shades[alpha];
                }
#endif
            }
        }
        x += g->advance * scale;
    }
}

unsigned display_mask_width(const wm_mask_font_t* font, const char* text, unsigned count)
{
    unsigned width = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        const wm_mask_glyph_t* g = find_glyph(font, text[i]);
        if (g)
        {
            width += g->advance;
        }
    }
    return width * mask_scale(font);
}

static int mask_scale(const wm_mask_font_t* font)
{
#if WM_COMPACT_FONTS
    return font->scale;
#else
    (void)font;
    return 1;
#endif
}

static const wm_mask_glyph_t* find_glyph(const wm_mask_font_t* font, char code)
{
    const char* p = strchr(font->codes, code);
    return p && code ? &font->glyphs[p - font->codes] : NULL;
}

// -----------------------------------------------------------------------------
// Fixed-width bitmap rows
// -----------------------------------------------------------------------------

void display_text_row(uint16_t*               pixels,
                      unsigned                width,
                      unsigned                row,
                      const char*             text,
                      const wm_bitmap_font_t* font,
                      unsigned                scale,
                      uint16_t                color)
{
    if (!scale || row / scale >= font->height)
    {
        return;
    }
    unsigned offset = (row / scale) * ((font->width + 7U) / 8U);
    while (*text && width)
    {
        const uint8_t* glyph = display_glyph(font, (uint8_t)*text++);
        for (unsigned x = 0; x < font->width && width; ++x)
        {
            bool lit = glyph && (glyph[offset + x / 8U] & (1U << (x % 8U)));
            for (unsigned i = 0; i < scale && width; ++i)
            {
                *pixels++ = lit ? color : 0;
                --width;
            }
        }
    }
}

const uint8_t* display_glyph(const wm_bitmap_font_t* font, uint8_t code)
{
    unsigned       stride = 1U + font->height * ((font->width + 7U) / 8U);
    const uint8_t* glyph  = font->glyphs;
    for (unsigned i = 0; i < font->glyph_count; ++i, glyph += stride)
    {
        if (*glyph == code)
        {
            return glyph + 1;
        }
    }
    return NULL;
}

// -----------------------------------------------------------------------------
// Meter fields
// -----------------------------------------------------------------------------

void display_voltage(char out[8], uint32_t mv)
{
    /* Even extreme calibration gains fit four digits and a decimal point.
     * Round from the original sample again whenever the unit changes. */
    uint32_t tenths = rounded(mv, 100U);
    if (tenths < 10000U)
    {
        memcpy(decimal(out, tenths), "V", 2);
    }
    else if (rounded(mv, 100000U) < 10000U)
    {
        memcpy(decimal(out, rounded(mv, 100000U)), "kV", 3);
    }
    else
    {
        memcpy(decimal(out, rounded(mv, 100000000U)), "MV", 3);
    }
}

void display_current(char out[7], uint32_t ma)
{
    /* Choose the format after rounding to tenths. For example, 99,950 mA
     * rounds to 100.0 A, so switch to "100A" now. Round whole amps from
     * the original milliamps to avoid rounding the same reading twice. */
    uint32_t tenths = rounded(ma, 100U);
    uint32_t whole  = rounded(ma, 1000U);
    if (tenths < 1000U)
    {
        memcpy(decimal(out, tenths), "A", 2);
    }
    else if (whole < 100000U)
    {
        memcpy(digits(out, whole, 1), "A", 2);
    }
    else
    {
        memcpy(digits(out, rounded(ma, 1000000U), 1), "kA", 3);
    }
}

void display_power(char out[6], uint32_t mw)
{
    uint32_t tenths = rounded(mw, 100U);
    uint32_t whole  = rounded(mw, 1000U);
    if (tenths < 1000U)
    {
        memcpy(decimal(out, tenths), "W", 2);
    }
    else if (whole < 10000U)
    {
        memcpy(digits(out, whole, 1), "W", 2);
    }
    else
    {
        memcpy(out, "OVRW", 5);
    }
}

void display_capacity(char out[16], uint64_t ma_us)
{
    /* Only whole mAh count. A saturated integral can exceed 32 bits in mAh. */
    char* end = digits(out, ma_us / WM_MA_US_PER_MAH, 1);
    memcpy(end, "mAh", 4);
}

void display_energy(char out[16], uint32_t wh, uint64_t remainder_uw_us)
{
    char* end = digits(out, wh, 1);
    /* The footer has 13 cells. Show completed hundredths while they fit. */
    if (wh < 100000000U)
    {
        *end++ = '.';
        end    = digits(end, remainder_uw_us / (WM_UW_US_PER_WH / 100U), 2);
    }
    memcpy(end, "Wh", 3);
}

void display_time(char out[12], uint32_t elapsed_ms)
{
    uint32_t seconds = elapsed_ms / 1000U;
    char*    end     = digits(out, seconds / 3600U, 2);
    *end++           = ':';
    end              = digits(end, seconds / 60U % 60U, 2);
    *end++           = ':';
    end              = digits(end, seconds % 60U, 2);
    *end             = '\0';
}

void display_pulse(char out[8], uint16_t us, bool disabled)
{
    if (disabled)
    {
        memcpy(out, "PWM OFF", 8);
        return;
    }
    char* end = digits(out, us, 1);
    memcpy(end, "us", 3);
}

// -----------------------------------------------------------------------------
// Integer formatting
// -----------------------------------------------------------------------------

static char* decimal(char* out, uint32_t tenths)
{
    out    = digits(out, tenths / 10U, 1);
    *out++ = '.';
    *out++ = '0' + tenths % 10U;
    return out;
}

static uint32_t rounded(uint32_t value, uint32_t divisor)
{
    return value / divisor + (value % divisor >= divisor / 2U);
}

static char* digits(char* out, uint64_t value, unsigned minimum)
{
    char     reversed[20];
    unsigned n = 0;
    do
    {
        reversed[n++] = '0' + value % 10U;
        value /= 10U;
    } while (value || n < minimum);
    while (n)
    {
        *out++ = reversed[--n];
    }
    return out;
}
