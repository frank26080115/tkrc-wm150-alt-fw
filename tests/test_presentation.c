/* Check the LCD splash and interim screen at the SPI and text boundaries. */

// -----------------------------------------------------------------------------
// Includes, observations and function prototypes
// -----------------------------------------------------------------------------

#include "drawing.h"
#include "lcd.h"
#include "middle/spi.h"
#include "runtime.h"
#include "screen.h"
#include "splash_decoder.h"
#include "sys_utils.h"
#include "version.h"
#include "wm_hardware.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct
{
    unsigned words, random_calls, clears, labels;
    uint32_t signature;
    bool version, width, unit, fault, fast;
} display_trace_t;

uint32_t gpio_set, gpio_clear;
static wm_runtime_snapshot_t frame;
static display_trace_t trace;
static uint32_t random_value, expected_signature;

static void test_splash_selection(void);
static void test_splash_fallback(void);
static void test_pwm_fault_refresh(void);
static void test_fast_label(void);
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
    test_pwm_fault_refresh();
    test_fast_label();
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

static void test_pwm_fault_refresh(void)
{
    frame.now_ms = 5000;
    frame.meter.fresh = true;
    frame.meter.sequence = 42;
    frame.pwm = (ppm_status_t){.width_us = 1740, .active = true};
    trace = (display_trace_t){0};
    screen_meter(true);
    assert(trace.clears == 1 && trace.width && trace.unit && !trace.fault);

    trace = (display_trace_t){0};
    ++frame.now_ms;
    screen_meter(false);
    assert(!trace.labels);

    /* Same tick and same scan. The fault alone must bypass the refresh limit. */
    frame.pwm = (ppm_status_t){.fault = true};
    screen_meter(false);
    assert(trace.fault && !trace.width && !trace.unit);

    /* Neither stale data nor later recovery restores the numeric field. */
    for (unsigned i = 0; i < 2; ++i)
    {
        trace = (display_trace_t){0};
        frame.now_ms += 200;
        frame.meter.fresh = i != 0;
        frame.meter.sequence += i;
        screen_meter(false);
        assert(trace.fault && !trace.width && !trace.unit);
    }

    /* A fresh boot supplies a healthy status and requests a new frame. */
    trace = (display_trace_t){0};
    frame.pwm = (ppm_status_t){.width_us = 1740, .active = true};
    screen_meter(true);
    assert(trace.width && trace.unit && !trace.fault);
}

static void test_fast_label(void)
{
    trace = (display_trace_t){0};
    assert(screen_idle());
    screen_fast();
    assert(trace.clears == 1 && trace.fast && trace.labels == 1);
    assert(screen_idle());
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

void lcd_draw_text_5x10(int x, int y, const char *text, uint16_t foreground, uint16_t background)
{
    assert(!trace.version && !strcmp(text, firmware_version));
    assert(x == 318 - 5 * (int)strlen(text) && y == 2);
    assert(foreground == 0xFFFF && background == 0);
    assert(trace.clears ? trace.words <= 7 : trace.words == 7 + 320 * 240);
    check_glyphs(&wm_font_5x10, text);
    trace.version = true;
}

// -----------------------------------------------------------------------------
// Interim screen drawing calls
// -----------------------------------------------------------------------------

void lcd_fill_rect(int x_start, int y_start, int x_end, int y_end, uint16_t color)
{
    assert(!trace.version && color == 0);
    if (x_start == 0 && y_start == 0 && x_end == 319 && y_end == 239)
    {
        assert(!trace.labels);
        ++trace.clears;
    }
}

void lcd_draw_text_8x16(int x, int y, const char *text, uint16_t foreground, uint16_t background)
{
    assert(background == 0);
    check_glyphs(&wm_font_8x16, text);
    ++trace.labels;
    if (!strcmp(text, "   PWM OFF   "))
    {
        /* Leading/trailing spaces cover the previous digits and unit. */
        assert(x == 96 && y == 185 && foreground == 0xF800);
        trace.fault = true;
    }
    else if (y == 185)
    {
        assert(foreground == 0xFFFF);
        if (x == 96)
        {
            assert(!strcmp(text, "      1740"));
            trace.width = true;
        }
        else
        {
            assert(x == 184 && !strcmp(text, "us"));
            trace.unit = true;
        }
    }
    else if (!strcmp(text, "PC STREAM MODE"))
    {
        assert(trace.clears == 1 && x == 104 && y == 112 && foreground == 0xFFFF);
        trace.fast = true;
    }
    else
    {
        assert(foreground != 0xF800);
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
// Runtime boundaries
// -----------------------------------------------------------------------------

void runtime_snapshot(wm_runtime_snapshot_t *out) { *out = frame; }
ppm_status_t ppm_status(void) { return frame.pwm; }
uint32_t get_tick_ms(void) { return frame.now_ms; }
void delay_ms(uint32_t ms) { (void)ms; }
uint32_t ui_random(void) { ++trace.random_calls; return random_value; }

wm_live_values_t wm_live_values(const wm_snapshot_t *snapshot)
{
    assert(snapshot->fresh);
    return (wm_live_values_t){12000, 2500, 30000};
}
