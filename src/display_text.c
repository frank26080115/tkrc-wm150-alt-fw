/* Render one row of a bitmap string and format meter fields without floats. */

// -----------------------------------------------------------------------------
// Includes and function prototypes
// -----------------------------------------------------------------------------

#include "display_text.h"

#include "meter_model.h"

#include <string.h>

static void reading(char *out, uint32_t milli, char unit);
static uint32_t rounded(uint32_t value, uint32_t divisor);
static char *digits(char *out, uint64_t value, unsigned minimum);

// -----------------------------------------------------------------------------
// Bitmap rows
// -----------------------------------------------------------------------------

void display_text_row(uint16_t *pixels, unsigned width, unsigned row, const char *text,
                      const wm_bitmap_font_t *font, unsigned scale, uint16_t color)
{
    if (!scale || row / scale >= font->height)
    {
        return;
    }
    unsigned offset = (row / scale) * ((font->width + 7U) / 8U);
    while (*text && width)
    {
        const uint8_t *glyph = display_glyph(font, (uint8_t)*text++);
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

const uint8_t *display_glyph(const wm_bitmap_font_t *font, uint8_t code)
{
    unsigned stride = 1U + font->height * ((font->width + 7U) / 8U);
    const uint8_t *glyph = font->glyphs;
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

void display_voltage(char out[7], uint32_t mv)
{
    reading(out, mv, 'V');
}

void display_current(char out[7], uint32_t ma)
{
    reading(out, ma, 'A');
}

void display_power(char out[6], uint32_t mw)
{
    reading(out, mw, 'W');
}

void display_capacity(char out[16], uint64_t ma_us)
{
    /* Only whole mAh count. A saturated integral can exceed 32 bits in mAh. */
    char *end = digits(out, ma_us / WM_MA_US_PER_MAH, 1);
    memcpy(end, "mAh", 4);
}

void display_time(char out[12], uint32_t elapsed_ms)
{
    uint32_t seconds = elapsed_ms / 1000U;
    char *end = digits(out, seconds / 3600U, 2);
    *end++ = ':';
    end = digits(end, seconds / 60U % 60U, 2);
    *end++ = ':';
    end = digits(end, seconds % 60U, 2);
    *end = '\0';
}

void display_pulse(char out[8], uint16_t us, bool fault)
{
    if (fault)
    {
        memcpy(out, "PWM OFF", 8);
        return;
    }
    char *end = digits(out, us, 1);
    memcpy(end, "us", 3);
}

// -----------------------------------------------------------------------------
// Integer formatting
// -----------------------------------------------------------------------------

static void reading(char *out, uint32_t milli, char unit)
{
    /* Choose precision after rounding directly from the original value.
     * A carry can increase the number of digits required by the whole part. */
    uint32_t hundredths = rounded(milli, 10U);
    uint32_t tenths = rounded(milli, 100U);
    uint32_t whole = rounded(milli, 1000U);
    if (unit != 'W' && hundredths < 10000U)
    {
        out = digits(out, hundredths / 100U, 1);
        *out++ = '.';
        out = digits(out, hundredths % 100U, 2);
    }
    else if (tenths < (unit == 'W' ? 1000U : 10000U))
    {
        out = digits(out, tenths / 10U, 1);
        *out++ = '.';
        *out++ = '0' + tenths % 10U;
    }
    else if (unit == 'W' && whole >= 10000U)
    {
        memcpy(out, "OVRW", 5);
        return;
    }
    else if (whole >= 100000U)
    {
        /* Even extreme calibration inputs must fit the six-cell field. */
        out = digits(out, rounded(milli, 1000000U), 1);
        *out++ = 'k';
    }
    else
    {
        out = digits(out, whole, 1);
    }
    *out++ = unit;
    *out = '\0';
}

static uint32_t rounded(uint32_t value, uint32_t divisor)
{
    return value / divisor + (value % divisor >= divisor / 2U);
}

static char *digits(char *out, uint64_t value, unsigned minimum)
{
    char reversed[20];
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
