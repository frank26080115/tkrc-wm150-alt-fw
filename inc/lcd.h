#ifndef WM150_LCD_H
#define WM150_LCD_H

/* The panel receives RGB565 words in row order inside an inclusive window. */
#include "wm_common.h"

void lcd_init(void);
void lcd_draw_splash(void);
void lcd_clear(uint16_t color);
void lcd_set_write_window(int x_start, int y_start, int x_end, int y_end);
void lcd_write_data(uint16_t data_word);

#endif /* WM150_LCD_H */
