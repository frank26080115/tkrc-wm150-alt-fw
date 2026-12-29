#ifndef WM150_DISPLAY_TEXT_H
#define WM150_DISPLAY_TEXT_H

/* Bitmap text for RGB565 rows and integer meter formatting. */
#include "data/meter_fonts.h"

/* Count excludes the unit when it is drawn separately. Row is signed and
 * relative to the baseline. Transparent pixels leave the cleared row alone. */
unsigned display_mask_width(const wm_mask_font_t* font, const char* text, unsigned count);
void     display_mask_row(uint16_t*             pixels,
                          unsigned              width,
                          int                   x,
                          int                   row,
                          const wm_mask_font_t* font,
                          const char*           text,
                          unsigned              count,
                          const uint16_t        shades[WM_MASK_LEVELS]);

/* Draw row zero through height * scale - 1. Erase the background of each
 * cell to black and leave any pixels beyond the clipped string untouched. */
void           display_text_row(uint16_t*               pixels,
                                unsigned                width,
                                unsigned                row,
                                const char*             text,
                                const wm_bitmap_font_t* font,
                                unsigned                scale,
                                uint16_t                color);
const uint8_t* display_glyph(const wm_bitmap_font_t* font, uint8_t code);

/* Unpadded ASCII, including units and a trailing NUL. */
void display_voltage(char out[8], uint32_t mv);
void display_current(char out[7], uint32_t ma);
void display_power(char out[6], uint32_t mw);
void display_capacity(char out[16], uint64_t ma_us);
void display_energy(char out[16], uint32_t wh, uint64_t remainder_uw_us);
void display_time(char out[12], uint32_t elapsed_ms);
void display_pulse(char out[8], uint16_t us, bool disabled);

#endif /* WM150_DISPLAY_TEXT_H */
