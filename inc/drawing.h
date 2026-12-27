#ifndef WM150_DRAWING_H
#define WM150_DRAWING_H

/* Direct-to-LCD drawing primitives. Line and rectangle endpoints are inclusive. */
#include "data/meter_fonts.h"

void lcd_draw_unscii(int x, int y, const char *text, uint16_t foreground, uint16_t background);
void lcd_draw_circle_quadrants(int x, int y, int radius, unsigned quadrant_mask, uint16_t color);
void lcd_fill_circle(int x, int y, int radius, uint16_t color);
void lcd_draw_rect_outline(int x_start, int y_start, int x_end, int y_end, uint16_t color);
void lcd_fill_rect(int x_start, int y_start, int x_end, int y_end, uint16_t color);
void lcd_draw_line(int x_start, int y_start, int x_end, int y_end, uint16_t color);
void lcd_draw_horizontal_line(int x_start, int x_end, int y, uint16_t color);
void lcd_draw_vertical_line(int x, int y_start, int y_end, uint16_t color);
void lcd_draw_pixel(int x, int y, uint16_t color);

#endif /* WM150_DRAWING_H */
