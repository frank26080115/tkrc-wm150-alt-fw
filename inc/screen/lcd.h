#ifndef WM150_LCD_H
#define WM150_LCD_H

/* The panel receives RGB565 words in row order inside an inclusive window. */
#include "wm_common.h"
#include "data/splash_data.h"

void lcd_init(void);
void lcd_draw_splash(const wm_splash_asset_t* images, size_t count);
void lcd_clear(uint16_t color);

/* Streaming rectangles own the bus exclusively. Send exactly width words
 * at a time. Keep the source immutable until row_done, then check for
 * failure before sending another row. Always poll end_rect until true,
 * including after a failed or cancelled row. It drains SPI and releases
 * CS. Failure stays visible until the next begin_rect. */
void lcd_begin_rect(unsigned x, unsigned y, unsigned width, unsigned height);
void lcd_send_row(const uint16_t* pixels, unsigned count);
bool lcd_row_done(void);
bool lcd_end_rect(void);
bool lcd_transfer_failed(void);

/* Synchronous primitives for initialization and the boot splash. */
void lcd_set_write_window(int x_start, int y_start, int x_end, int y_end);
void lcd_write_data(uint16_t data_word);

#endif /* WM150_LCD_H */
