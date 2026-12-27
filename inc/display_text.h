#ifndef WM150_DISPLAY_TEXT_H
#define WM150_DISPLAY_TEXT_H

/* Bitmap text for RGB565 rows and fixed-width meter fields. */
#include "data/lcd_assets.h"

/* Draw row zero through height * scale - 1. Erase the background of each
 * cell to black and leave any pixels beyond the clipped string untouched. */
void display_text_row(uint16_t *pixels, unsigned width, unsigned row, const char *text,
                      const wm_bitmap_font_t *font, unsigned scale, uint16_t color);
const uint8_t *display_glyph(const wm_bitmap_font_t *font, uint8_t code);

/* Unpadded ASCII, including units and a trailing NUL. */
void display_voltage(char out[7], uint32_t mv);
void display_current(char out[7], uint32_t ma);
void display_power(char out[6], uint32_t mw);
void display_capacity(char out[16], uint64_t ma_us);
void display_time(char out[12], uint32_t elapsed_ms);
void display_pulse(char out[8], uint16_t us, bool fault);

#endif /* WM150_DISPLAY_TEXT_H */
