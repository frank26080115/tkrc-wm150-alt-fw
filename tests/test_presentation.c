/* Check the LCD splash at the SPI and text boundaries. */

// -----------------------------------------------------------------------------
// Includes, observations and function prototypes
// -----------------------------------------------------------------------------

#include "screen/drawing.h"
#include "screen/lcd.h"
#include "middle/spi.h"
#include "screen/splash_decoder.h"
#include "sys_utils.h"
#include "version.h"
#include "wm_hardware.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct
{
    unsigned words, random_calls, clears;
    uint32_t signature;
    bool version;
} display_trace_t;

uint32_t gpio_set, gpio_clear;
static display_trace_t trace;
static uint32_t random_value, expected_signature;

static void test_splash_selection(void);
static void test_splash_fallback(void);
static void check_image(const wm_splash_asset_t *images, size_t count, uint32_t draw);
static void collect_row(const uint16_t *row);
static void check_glyphs(const wm_bitmap_font_t *font, const char *text);

// -----------------------------------------------------------------------------
// Presentation cases
// -----------------------------------------------------------------------------

int main(void)
{
    test_splash_selection();
    test_splash_fallback();
    puts("WM150 presentation tests passed");
    return 0;
}

static void test_splash_selection(void)
{
    /* Check every linked image both alone and through a wrapped selection. */
    for (size_t i = 0; i < wm_splash_count; ++i)
    {
        check_image(&wm_splash_images[i], 1, UINT32_MAX);
        check_image(wm_splash_images, wm_splash_count, i + 2 * wm_splash_count);
    }
}

static void test_splash_fallback(void)
{
    trace = (display_trace_t){0};
    lcd_draw_splash(NULL, 0);
    assert(!trace.random_calls && trace.clears == 1 && trace.version);

    /* A corrupt selected record must leave a black field under the version. */
    const uint8_t truncated[] = {8, 0, 0, 0, 160, 0, 120, 2};
    wm_splash_asset_t bad = {truncated, sizeof truncated};
    trace = (display_trace_t){0};
    lcd_draw_splash(&bad, 1);
    assert(trace.clears == 1 && trace.version);
}

// -----------------------------------------------------------------------------
// Full-screen transfer and overlay
// -----------------------------------------------------------------------------

static void check_image(const wm_splash_asset_t *images, size_t count, uint32_t draw)
{
    expected_signature = 0;
    assert(splash_decode(&images[draw % count], collect_row));
    trace = (display_trace_t){0};
    random_value = draw;
    lcd_draw_splash(images, count);
    assert(trace.random_calls == 1 && !trace.clears && trace.version);
    assert(trace.signature == expected_signature && gpio_set == WM_LCD_CS_PIN);
}

static void collect_row(const uint16_t *row)
{
    for (unsigned i = 0; i < WM_LCD_WIDTH; ++i)
    {
        expected_signature = expected_signature * 33U + row[i];
    }
}

void spi_transfer_word(uint16_t word)
{
    static const uint16_t window[] = {0x2A, 0, 319, 0x2B, 0, 239, 0x2C};
    assert(!trace.version && !trace.clears);
    if (trace.words < sizeof(window) / sizeof(window[0]))
    {
        assert(word == window[trace.words]);
    }
    else
    {
        trace.signature = trace.signature * 33U + word;
    }
    if (trace.words == 0 || trace.words == 3 || trace.words == 6)
    {
        assert(gpio_clear == WM_LCD_DC_PIN);
    }
    else
    {
        assert(gpio_clear == WM_LCD_CS_PIN && gpio_set == WM_LCD_DC_PIN);
    }
    ++trace.words;
    gpio_set = gpio_clear = 0;
}

void lcd_draw_unscii(int x, int y, const char *text, uint16_t foreground, uint16_t background)
{
    assert(!trace.version && !strcmp(text, firmware_version));
    assert(x == 318 - 8 * (int)strlen(text) && y == 2);
    assert(foreground == 0xFFFF && background == 0);
    assert(trace.clears ? trace.words <= 7 : trace.words == 7 + 320 * 240);
    check_glyphs(&wm_unscii_8, text);
    trace.version = true;
}

// -----------------------------------------------------------------------------
// Splash fallback and font checks
// -----------------------------------------------------------------------------

void lcd_fill_rect(int x_start, int y_start, int x_end, int y_end, uint16_t color)
{
    assert(!trace.version && color == 0);
    if (x_start == 0 && y_start == 0 && x_end == 319 && y_end == 239)
    {
        ++trace.clears;
    }
}

static void check_glyphs(const wm_bitmap_font_t *font, const char *text)
{
    unsigned stride = 1 + font->height * ((font->width + 7) / 8);
    while (*text)
    {
        uint8_t code = *text++;
        unsigned i = 0;
        while (i < font->glyph_count && font->glyphs[i * stride] != code)
        {
            ++i;
        }
        assert(code == ' ' || i < font->glyph_count);
    }
}

// -----------------------------------------------------------------------------
// Unused asynchronous bus operations
// -----------------------------------------------------------------------------

void delay_ms(uint32_t ms) { (void)ms; }
uint32_t ui_random(void) { ++trace.random_calls; return random_value; }
void spi_begin_transfer(void) { assert(false); }
bool spi_send_row(const uint16_t *pixels, unsigned count)
{
    (void)pixels;
    (void)count;
    assert(false);
    return false;
}
bool spi_row_done(void) { assert(false); return false; }
bool spi_bus_idle(void) { assert(false); return false; }
bool spi_transfer_failed(void) { assert(false); return false; }
