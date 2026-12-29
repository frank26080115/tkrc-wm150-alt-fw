/* Simulated LCD. A row remains owned by DMA until its completion is polled. */

#include "panel.h"
#include "screen/lcd.h"

#include <assert.h>
#include <string.h>

uint16_t panel_pixels[240][320];
unsigned panel_windows, panel_words, panel_rows;
bool panel_busy, panel_hold, panel_shifting, panel_error;

static unsigned left, next, width, bottom;
static uint16_t saved[320];
static const uint16_t *source;

void panel_reset(void)
{
    panel_busy = panel_hold = panel_shifting = panel_error = false;
    panel_windows = panel_rows = panel_words = 0;
    source = NULL;
    memset(panel_pixels, 0xA5, sizeof panel_pixels);
}

void panel_expect_roboto(unsigned x, unsigned baseline, const char *text,
                         const wm_mask_font_t *font, uint16_t color)
{
    /* Check the entire source glyph, including every pixel of a 4x block,
     * independently of the firmware's row clipping and color ramps. */
    unsigned scale = WM_COMPACT_FONTS && font == &wm_roboto_large ? 4U : 1U;
    for (; *text; ++text)
    {
        const char *code = strchr(font->codes, *text);
        assert(code);
        const wm_mask_glyph_t *g = &font->glyphs[code - font->codes];
        for (unsigned i = 0; i < g->width * g->height; ++i)
        {
#if WM_COMPACT_FONTS
            unsigned byte = font->pixels[g->offset + i / 8];
            unsigned a = byte & (0x80U >> (i % 8)) ? 15 : 0;
#else
            unsigned byte = font->pixels[g->offset + i / 2];
            unsigned a = (i % 2) ? byte % 16 : byte / 16;
#endif
            /* The 16 px dash overhangs its advance. Transparent pixels
             * there may contain ink from the following dash. */
            if (!a && text[1] && g->left + i % g->width >= g->advance)
            {
                continue;
            }
            unsigned r = ((color >> 11) * a + 7) / 15;
            unsigned green = (((color >> 5) & 63) * a + 7) / 15;
            unsigned b = ((color & 31) * a + 7) / 15;
            unsigned px = x + scale * (g->left + i % g->width);
            unsigned py = baseline + scale * (g->top + i / g->width);
            assert(px + scale <= 320 && py + scale <= 240);
            for (unsigned dy = 0; dy < scale; ++dy)
            {
                for (unsigned dx = 0; dx < scale; ++dx)
                {
                    assert(panel_pixels[py + dy][px + dx] == ((r << 11) | (green << 5) | b));
                }
            }
        }
        x += g->advance * scale;
    }
}

void panel_expect_text(unsigned x, unsigned y, const char *text, const wm_bitmap_font_t *font,
                       unsigned scale, uint16_t color)
{
    /* The fixed fonts tested here store one byte per row, leftmost bit first. */
    assert(font->width <= 8 && x + strlen(text) * font->width * scale <= 320);
    assert(y + font->height * scale <= 240);
    while (*text)
    {
        const uint8_t *glyph = font->glyphs;
        unsigned i = 0;
        while (i < font->glyph_count && *glyph != (uint8_t)*text)
        {
            glyph += 1 + font->height;
            ++i;
        }
        assert(i < font->glyph_count);
        for (unsigned row = 0; row < scale * font->height; ++row)
        {
            uint8_t bits = glyph[1 + row / scale];
            for (unsigned col = 0; col < scale * font->width; ++col)
            {
                uint16_t expected = bits & (1U << (col / scale)) ? color : 0;
                assert(panel_pixels[y + row][x + col] == expected);
            }
        }
        x += scale * font->width;
        ++text;
    }
}

void panel_expect_fast(void)
{
    panel_expect_roboto(92, 126, "PC STREAM MODE", &wm_roboto_16, 0xFFFF);
    for (unsigned y = 0; y < 240; ++y)
    {
        for (unsigned x = 0; x < 320; ++x)
        {
            if (y < 114 || y >= 126 || x < 92 || x >= 228)
            {
                assert(panel_pixels[y][x] == 0);
            }
        }
    }
}

void lcd_begin_rect(unsigned x, unsigned y, unsigned w, unsigned h)
{
    assert(!panel_busy && !source && w && h);
    assert(x < 320 && w <= 320 - x && y < 240 && h <= 240 - y);
    left = x;
    next = y;
    width = w;
    bottom = y + h;
    ++panel_windows;
    panel_busy = true;
    panel_error = false;
}

void lcd_send_row(const uint16_t *pixels, unsigned count)
{
    assert(panel_busy && !source && count == width && next < bottom);
    source = pixels;
    memcpy(saved, source, width * sizeof(*source));
}

bool lcd_row_done(void)
{
    assert(panel_busy);
    if (!source)
    {
        return true;
    }
    assert(!memcmp(source, saved, width * sizeof(*source)));
    if (panel_hold)
    {
        return false;
    }
    if (!panel_error)
    {
        memcpy(&panel_pixels[next++][left], source, width * sizeof(*source));
        ++panel_rows;
        panel_words += width;
    }
    source = NULL;
    return true;
}

bool lcd_end_rect(void)
{
    assert(panel_busy);
    if (!lcd_row_done() || panel_shifting)
    {
        return false;
    }
    panel_busy = false;
    return true;
}

bool lcd_transfer_failed(void)
{
    return panel_error;
}
