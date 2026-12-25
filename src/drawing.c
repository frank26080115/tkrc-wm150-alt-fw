/* WM150 drawing primitives. Pixels stream directly to the controller's RAM. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "drawing.h"

#include "lcd.h"
#include "wm_hardware.h"

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static void draw_text(int x, int y, const char *text, const wm_bitmap_font_t *font,
                      uint16_t foreground, uint16_t background);
static const uint8_t *find_glyph(const wm_bitmap_font_t *font, uint8_t character, int stride);

// -----------------------------------------------------------------------------
// Images and text
// -----------------------------------------------------------------------------

void lcd_draw_indexed_image(int x, int y, const wm_indexed_image_t *image)
{
    int width = image->width;
    int height = image->height;
    if (width < 1 || height < 1 || x < 0 || y < 0 ||
        x > (int)WM_LCD_WIDTH - width || y > (int)WM_LCD_HEIGHT - height)
    {
        return;
    }

    lcd_set_write_window(x, y, x + width - 1, y + height - 1);
    for (int pixel = 0; pixel < width * height; ++pixel)
    {
        lcd_write_data(image->palette[image->pixels[pixel]]);
    }
}

void lcd_draw_text_5x10(int x, int y, const char *text, uint16_t foreground, uint16_t background)
{
    draw_text(x, y, text, &wm_font_5x10, foreground, background);
}

void lcd_draw_text_7x14(int x, int y, const char *text, uint16_t foreground, uint16_t background)
{
    draw_text(x, y, text, &wm_font_7x14, foreground, background);
}

void lcd_draw_text_8x16(int x, int y, const char *text, uint16_t foreground, uint16_t background)
{
    draw_text(x, y, text, &wm_font_8x16, foreground, background);
}

void lcd_draw_text_10x20(int x, int y, const char *text, uint16_t foreground, uint16_t background)
{
    draw_text(x, y, text, &wm_font_10x20, foreground, background);
}

// -----------------------------------------------------------------------------
// Circles and arcs
// -----------------------------------------------------------------------------

void lcd_draw_circle_quadrants(int x, int y, int radius, unsigned quadrant_mask, uint16_t color)
{
    /* Clockwise quadrants from the top left. Include each axis only when both
     * adjacent quadrants are selected, as on the round ends of the power bars.
     */
    if ((quadrant_mask & 3U) == 3U)
    {
        lcd_draw_pixel(x, y - radius, color);
    }
    if ((quadrant_mask & 6U) == 6U)
    {
        lcd_draw_pixel(x + radius, y, color);
    }
    if ((quadrant_mask & 12U) == 12U)
    {
        lcd_draw_pixel(x, y + radius, color);
    }
    if ((quadrant_mask & 9U) == 9U)
    {
        lcd_draw_pixel(x - radius, y, color);
    }

    int dx = 0;
    int dy = radius;
    int error = 1 - radius;
    while (dx < dy)
    {
        if (error >= 0)
        {
            --dy;
            error -= 2 * dy;
        }
        ++dx;
        error += 2 * dx + 1;
        if (quadrant_mask & 1U)
        {
            lcd_draw_pixel(x - dy, y - dx, color);
            lcd_draw_pixel(x - dx, y - dy, color);
        }
        if (quadrant_mask & 2U)
        {
            lcd_draw_pixel(x + dy, y - dx, color);
            lcd_draw_pixel(x + dx, y - dy, color);
        }
        if (quadrant_mask & 4U)
        {
            lcd_draw_pixel(x + dy, y + dx, color);
            lcd_draw_pixel(x + dx, y + dy, color);
        }
        if (quadrant_mask & 8U)
        {
            lcd_draw_pixel(x - dy, y + dx, color);
            lcd_draw_pixel(x - dx, y + dy, color);
        }
    }
}

void lcd_fill_circle(int x, int y, int radius, uint16_t color)
{
    lcd_draw_pixel(x, y - radius, color);
    lcd_draw_pixel(x, y + radius, color);
    lcd_draw_horizontal_line(x - radius, x + radius, y, color);

    int dx = 0;
    int dy = radius;
    int error = 1 - radius;
    while (dx < dy)
    {
        if (error >= 0)
        {
            --dy;
            error -= 2 * dy;
        }
        ++dx;
        error += 2 * dx + 1;
        lcd_draw_horizontal_line(x - dx, x + dx, y + dy, color);
        lcd_draw_horizontal_line(x - dx, x + dx, y - dy, color);
        lcd_draw_horizontal_line(x - dy, x + dy, y + dx, color);
        lcd_draw_horizontal_line(x - dy, x + dy, y - dx, color);
    }
}

// -----------------------------------------------------------------------------
// Lines, rectangles and pixels
// -----------------------------------------------------------------------------

void lcd_draw_line(int x_start, int y_start, int x_end, int y_end, uint16_t color)
{
    if (x_start == x_end)
    {
        lcd_draw_vertical_line(x_start, y_start, y_end, color);
        return;
    }
    if (y_start == y_end)
    {
        lcd_draw_horizontal_line(x_start, x_end, y_start, color);
        return;
    }

    int sx = (x_start < x_end) ? 1 : -1;
    int sy = (y_start < y_end) ? 1 : -1;
    int dx = (x_end - x_start) * sx;
    int dy = (y_end - y_start) * sy;
    int error = dx - dy;
    for (;;)
    {
        lcd_draw_pixel(x_start, y_start, color);
        if (x_start == x_end && y_start == y_end)
        {
            return;
        }
        int twice_error = 2 * error;
        if (twice_error >= -dy)
        {
            error -= dy;
            x_start += sx;
        }
        if (twice_error <= dx)
        {
            error += dx;
            y_start += sy;
        }
    }
}

void lcd_fill_rect(int x_start, int y_start, int x_end, int y_end, uint16_t color)
{
    if (x_start < 0)
    {
        x_start = 0;
    }
    if (y_start < 0)
    {
        y_start = 0;
    }
    if (x_end >= (int)WM_LCD_WIDTH)
    {
        x_end = WM_LCD_WIDTH - 1;
    }
    if (y_end >= (int)WM_LCD_HEIGHT)
    {
        y_end = WM_LCD_HEIGHT - 1;
    }
    if (x_start > x_end || y_start > y_end)
    {
        return;
    }

    lcd_set_write_window(x_start, y_start, x_end, y_end);
    int count = (x_end - x_start + 1) * (y_end - y_start + 1);
    for (int i = 0; i < count; ++i)
    {
        lcd_write_data(color);
    }
}

void lcd_draw_rect_outline(int x_start, int y_start, int x_end, int y_end, uint16_t color)
{
    lcd_draw_horizontal_line(x_start, x_end, y_start, color);
    lcd_draw_horizontal_line(x_start, x_end, y_end, color);
    lcd_draw_vertical_line(x_start, y_start, y_end, color);
    lcd_draw_vertical_line(x_end, y_start, y_end, color);
}

void lcd_draw_horizontal_line(int x_start, int x_end, int y, uint16_t color)
{
    if (x_start > x_end)
    {
        lcd_fill_rect(x_end, y, x_start, y, color);
    }
    else
    {
        lcd_fill_rect(x_start, y, x_end, y, color);
    }
}

void lcd_draw_vertical_line(int x, int y_start, int y_end, uint16_t color)
{
    if (y_start > y_end)
    {
        lcd_fill_rect(x, y_end, x, y_start, color);
    }
    else
    {
        lcd_fill_rect(x, y_start, x, y_end, color);
    }
}

void lcd_draw_pixel(int x, int y, uint16_t color)
{
    if ((unsigned)x < WM_LCD_WIDTH && (unsigned)y < WM_LCD_HEIGHT)
    {
        lcd_set_write_window(x, y, x, y);
        lcd_write_data(color);
    }
}

// -----------------------------------------------------------------------------
// Font helpers
// -----------------------------------------------------------------------------

static void draw_text(int x, int y, const char *text, const wm_bitmap_font_t *font,
                      uint16_t foreground, uint16_t background)
{
    int width = font->width;
    int height = font->height;
    int row_bytes = (width + 7) / 8;
    if (x < 0 || y < 0 || y > (int)WM_LCD_HEIGHT - height)
    {
        return;
    }

    while (*text && x <= (int)WM_LCD_WIDTH - width)
    {
        const uint8_t *glyph = find_glyph(font, (uint8_t)*text++, 1 + height * row_bytes);
        lcd_set_write_window(x, y, x + width - 1, y + height - 1);
        for (int row = 0; row < height; ++row)
        {
            for (int col = 0; col < width; ++col)
            {
                int byte = row * row_bytes + col / 8;
                bool set = glyph && (glyph[byte] & (1U << (col % 8)));
                lcd_write_data(set ? foreground : background);
            }
        }
        x += width;
    }
}

static const uint8_t *find_glyph(const wm_bitmap_font_t *font, uint8_t character, int stride)
{
    const uint8_t *code = font->glyphs;
    for (int i = 0; i < font->glyph_count; ++i, code += stride)
    {
        if (*code == character)
        {
            return code + 1;
        }
    }
    return NULL;
}
