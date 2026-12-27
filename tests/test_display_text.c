/* Native meter formatter and row rendering tests using the linked fonts. */

#include "display_text.h"
#include "meter_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_readings(void);
static void test_footer(void);
static void test_unit_glyphs(void);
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
    test_scaled_rows();
    puts("WM150 meter text and scaled bitmap row tests passed");
    return 0;
}

static void test_readings(void)
{
    static const struct
    {
        uint32_t milli;
        const char *voltage, *current, *power;
    } cases[] = {
        {0,          "0.00V",  "0.00A",  "0.0W"},
        {4,          "0.00V",  "0.00A",  "0.0W"},
        {5,          "0.01V",  "0.01A",  "0.0W"},
        {50,         "0.05V",  "0.05A",  "0.1W"},
        {9995,       "10.00V", "10.00A", "10.0W"},
        {50000,      "50.00V", "50.00A", "50.0W"},
        {99949,      "99.95V", "99.95A", "99.9W"},
        {99950,      "99.95V", "99.95A", "100W"},
        {99994,      "99.99V", "99.99A", "100W"},
        {99995,      "100.0V", "100.0A", "100W"},
        {100499,     "100.5V", "100.5A", "100W"},
        {100500,     "100.5V", "100.5A", "101W"},
        {160000,     "160.0V", "160.0A", "160W"},
        {999949,     "999.9V", "999.9A", "1000W"},
        {999950,     "1000V",  "1000A",  "1000W"},
        {9999499,    "9999V",  "9999A",  "9999W"},
        {9999500,    "10000V", "10000A", "OVRW"},
        {99999499,   "99999V", "99999A", "OVRW"},
        {99999500,   "100kV",  "100kA",  "OVRW"},
        {UINT32_MAX, "4295kV", "4295kA", "OVRW"}
    };

    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i)
    {
        char v[8] = "???????", a[8] = "???????", w[7] = "??????";
        display_voltage(v, cases[i].milli);
        display_current(a, cases[i].milli);
        display_power(w, cases[i].milli);
        assert(!v[7] && !a[7] && !w[6]);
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
    check_glyphs(&wm_font_5x10, "0123456789:vmAhus.PWM OFF");
    check_glyphs(&wm_font_8x16, "0123456789.-kVAWOVRPC STREAM MODE");
    assert(!display_glyph(&wm_font_5x10, '?'));
}

static void test_scaled_rows(void)
{
    check_row(&wm_font_5x10, "PWM OFF", 1);
    check_row(&wm_font_8x16, "50.00V", 1);
    check_row(&wm_font_8x16, "PC STREAM MODE", 2);
    check_row(&wm_font_8x16, "160.0A", 4);
    check_row(&wm_font_10x20, "0123", 1);

    /* The lowercase h starts with an ascender at column 1. Clipping can
     * end inside that expanded column and must not erase the next cell. */
    uint16_t row[] = {1, 2, 3, 4, 5};
    display_text_row(row, 3, 4, "h", &wm_font_5x10, 2, 0xFFFF);
    assert(!row[0] && !row[1] && row[2] == 0xFFFF && row[3] == 4);
    display_text_row(row, 5, 20, "h", &wm_font_5x10, 2, 0);
    display_text_row(row, 5, 0, "h", &wm_font_5x10, 0, 0);
    assert(row[2] == 0xFFFF && row[3] == 4 && row[4] == 5);
    display_text_row(row, 5, 5, "?", &wm_font_5x10, 1, 0xFFFF);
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
