#ifndef WM150_DRAWING_H
#define WM150_DRAWING_H

/* Direct-to-LCD drawing primitives. Line and rectangle endpoints are inclusive. */
#include "data/lcd_assets.h"

void lcd_draw_indexed_image(int x, int y, const wm_indexed_image_t *image);
void lcd_draw_text_5x10(int x, int y, const char *text, uint16_t foreground, uint16_t background);
void lcd_draw_text_7x14(int x, int y, const char *text, uint16_t foreground, uint16_t background);
void lcd_draw_text_8x16(int x, int y, const char *text, uint16_t foreground, uint16_t background);
void lcd_draw_text_10x20(int x, int y, const char *text, uint16_t foreground, uint16_t background);

/* The stock screen selects English, using only single-byte glyphs. */
#define lcd_draw_text_14px lcd_draw_text_7x14
#define lcd_draw_text_16px lcd_draw_text_8x16

void lcd_draw_circle_quadrants(int x, int y, int radius, unsigned quadrant_mask, uint16_t color);
void lcd_fill_circle(int x, int y, int radius, uint16_t color);
void lcd_draw_rect_outline(int x_start, int y_start, int x_end, int y_end, uint16_t color);
void lcd_fill_rect(int x_start, int y_start, int x_end, int y_end, uint16_t color);
void lcd_draw_line(int x_start, int y_start, int x_end, int y_end, uint16_t color);
void lcd_draw_horizontal_line(int x_start, int x_end, int y, uint16_t color);
void lcd_draw_vertical_line(int x, int y_start, int y_end, uint16_t color);
void lcd_draw_pixel(int x, int y, uint16_t color);

#endif /* WM150_DRAWING_H */
