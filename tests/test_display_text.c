/* Native meter formatter and row rendering tests using the linked fonts. */

#include "screen/display_text.h"
#include "meter_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_readings(void);
static void test_footer(void);
static void test_unit_glyphs(void);
static void test_coverage_rows(void);
static void test_scaled_rows(void);
static void check_glyphs(const wm_bitmap_font_t *font, const char *required);
static void check_row(const wm_bitmap_font_t *font, const char *text, unsigned scale);

// -----------------------------------------------------------------------------
// Field sizes and precision
// -----------------------------------------------------------------------------

int main(void)
{
    test_readings();
    test_footer();
    test_unit_glyphs();
    test_coverage_rows();
    test_scaled_rows();
    puts("WM150 meter text, proportional and fixed bitmap row tests passed");
    return 0;
}

static void test_readings(void)
{
    static const struct
    {
        uint32_t milli;
        const char *voltage, *current, *power;
    } cases[] = {
        {0,          "0.0V",    "0.0A",  "0.0W"},
        {49,         "0.0V",    "0.0A",  "0.0W"},
        {50,         "0.1V",    "0.1A",  "0.1W"},
        {9995,       "10.0V",   "10.0A", "10.0W"},
        {50000,      "50.0V",   "50.0A", "50.0W"},
        {99949,      "99.9V",   "99.9A", "99.9W"},
        {99950,      "100.0V",  "100A",  "100W"},
        {100000,     "100.0V",  "100A",  "100W"},
        {100499,     "100.5V",  "100A",  "100W"},
        {100500,     "100.5V",  "101A",  "101W"},
        {160000,     "160.0V",  "160A",  "160W"},
        {999949,     "999.9V",  "1000A", "1000W"},
        {999950,     "1.0kV",   "1000A", "1000W"},
        {9999499,    "10.0kV",  "9999A", "9999W"},
        {9999500,    "10.0kV",  "10000A", "OVRW"},
        {99999499,   "100.0kV", "99999A", "OVRW"},
        {99999500,   "100.0kV", "100kA",  "OVRW"},
        {999949999,  "999.9kV", "1000kA", "OVRW"},
        {999950000,  "1.0MV",   "1000kA", "OVRW"},
        {UINT32_MAX, "4.3MV",   "4295kA", "OVRW"}
    };

    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i)
    {
        char v[9] = "????????", a[8] = "???????", w[7] = "??????";
        display_voltage(v, cases[i].milli);
        display_current(a, cases[i].milli);
        display_power(w, cases[i].milli);
        assert(!v[8] && !a[7] && !w[6]);
        assert(!strcmp(v, cases[i].voltage));
        assert(!strcmp(a, cases[i].current));
        assert(!strcmp(w, cases[i].power));
    }
}

static void test_footer(void)
{
    char capacity[16], time[12], pulse[8];
    display_capacity(capacity, WM_MA_US_PER_MAH - 1);
    assert(!strcmp(capacity, "0mAh"));
    display_capacity(capacity, 35 * WM_MA_US_PER_MAH);
    assert(!strcmp(capacity, "35mAh"));
    display_capacity(capacity, UINT64_MAX);
    assert(!strcmp(capacity, "5124095576mAh"));
    display_energy(capacity, 0, WM_UW_US_PER_WH / 100 - 1);
    assert(!strcmp(capacity, "0.00Wh"));
    display_energy(capacity, 12, WM_UW_US_PER_WH / 100);
    assert(!strcmp(capacity, "12.01Wh"));
    display_energy(capacity, 99999999, WM_UW_US_PER_WH - 1);
    assert(!strcmp(capacity, "99999999.99Wh"));
    display_energy(capacity, UINT32_MAX, 0);
    assert(!strcmp(capacity, "4294967295Wh"));

    display_time(time, 999U);
    assert(!strcmp(time, "00:00:00"));
    display_time(time, 3599999U);
    assert(!strcmp(time, "00:59:59"));
    display_time(time, 3600000U);
    assert(!strcmp(time, "01:00:00"));
    display_time(time, UINT32_MAX);
    assert(!strcmp(time, "1193:02:47"));

    display_pulse(pulse, 1500U, false);
    assert(!strcmp(pulse, "1500us"));
    display_pulse(pulse, 900U, false);
    assert(!strcmp(pulse, "900us"));
    display_pulse(pulse, UINT16_MAX, false);
    assert(!strcmp(pulse, "65535us"));
    display_pulse(pulse, 1500U, true);
    assert(!strcmp(pulse, "PWM OFF"));
}

// -----------------------------------------------------------------------------
// Bitmap visibility, scaling and clipping
// -----------------------------------------------------------------------------

static void test_unit_glyphs(void)
{
    assert(strspn("0123456789.-kMVAWOR", wm_roboto_16.codes) == strlen("0123456789.-kMVAWOR"));
    assert(strspn("0123456789.-", wm_roboto_large.codes) == strlen("0123456789.-"));
    check_glyphs(&wm_unscii_8, "0123456789:mAhusPWM OFFv.");
    assert(display_mask_width(&wm_roboto_16, "PC STREAM MODE", 14) == 136);
#if WM_COMPACT_FONTS
    assert(wm_roboto_large.pixels == wm_roboto_16.pixels);
    assert(wm_roboto_large.glyphs == wm_roboto_16.glyphs);
    assert(wm_roboto_16.scale == 1 && wm_roboto_large.scale == 4);
#endif
    assert(!display_glyph(&wm_unscii_8, '?'));
}

static void test_coverage_rows(void)
{
    /* An odd-width mask starts its second row partway through a byte.
     * Exercise clipping on both edges and transparency over existing ink. */
    const wm_mask_glyph_t glyph = {0, 3, 2, 4, 0, -2};
#if WM_COMPACT_FONTS
    const uint8_t mask[] = {0xBC};  /* Rows 101 and 111 */
    const wm_mask_font_t font = {"X", &glyph, mask, 1};
    const uint16_t shades[] = {0, 11};
#else
    const uint8_t mask[] = {0x10, 0x34, 0x56};
    const wm_mask_font_t font = {"X", &glyph, mask};
    const uint16_t shades[16] = {0, 11, 22, 33, 44, 55, 66};
#endif
    uint16_t row[] = {1, 2, 3, 4, 5};
    assert(display_mask_width(&font, "X?X", 3) == 8);
    display_mask_row(row + 1, 3, 1, -2, &font, "X", 1, shades);
    assert(row[0] == 1 && row[1] == 2 && row[2] == 11 && row[3] == 4 && row[4] == 5);
    display_mask_row(row + 1, 3, -1, -1, &font, "X", 1, shades);
    assert(row[0] == 1 && row[3] == 4 && row[4] == 5);
    assert(row[1] == (WM_COMPACT_FONTS ? 11 : 55));
    assert(row[2] == (WM_COMPACT_FONTS ? 11 : 66));
}

static void test_scaled_rows(void)
{
    check_row(&wm_unscii_8, "1500us", 1);
    check_row(&wm_unscii_8, "PWM OFF", 1);
    check_row(&wm_unscii_8, "v2.0", 1);
    check_row(&wm_unscii_8, "123", 2);

    /* The lowercase h starts with an ascender at column 1. Clipping can
     * end inside that expanded column and must not erase the next cell. */
    uint16_t row[] = {1, 2, 3, 4, 5};
    display_text_row(row, 3, 4, "h", &wm_unscii_8, 2, 0xFFFF);
    assert(!row[0] && !row[1] && row[2] == 0xFFFF && row[3] == 4);
    display_text_row(row, 5, 20, "h", &wm_unscii_8, 2, 0);
    display_text_row(row, 5, 0, "h", &wm_unscii_8, 0, 0);
    assert(row[2] == 0xFFFF && row[3] == 4 && row[4] == 5);
    display_text_row(row, 5, 5, "?", &wm_unscii_8, 1, 0xFFFF);
    assert(!row[0] && !row[1] && !row[2] && !row[3] && !row[4]);
}

static void check_glyphs(const wm_bitmap_font_t *font, const char *required)
{
    for (; *required; ++required)
    {
        const uint8_t *glyph = display_glyph(font, (uint8_t)*required);
        assert(glyph);
        unsigned lit = 0;
        for (unsigned y = 0; y < font->height; ++y)
        {
            lit |= glyph[y];
        }
        assert((*required == ' ') == (lit == 0));
    }
}

static void check_row(const wm_bitmap_font_t *font, const char *text, unsigned scale)
{
    uint16_t row[320];
    unsigned length = strlen(text) * font->width * scale;
    assert(length < 320);
    for (unsigned y = 0; y < font->height * scale; ++y)
    {
        memset(row, 0x55, sizeof row);
        display_text_row(row, 320, y, text, font, scale, 0x46FF);
        assert(row[length] == 0x5555);
        for (unsigned x = 0; x < length; ++x)
        {
            unsigned source = x / scale;
            uint8_t code = text[source / font->width];
            const uint8_t *glyph = display_glyph(font, code);
            assert(glyph);
            unsigned col = source % font->width;
            unsigned offset = (y / scale) * ((font->width + 7) / 8) + col / 8;
            bool lit = glyph[offset] & (1U << (col % 8));
            assert(row[x] == (lit ? 0x46FF : 0));
        }
    }
}
