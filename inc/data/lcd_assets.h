#ifndef WM150_DATA_LCD_ASSETS_H
#define WM150_DATA_LCD_ASSETS_H

/* Flash-resident artwork and single-byte fonts from the WM150 application. */
#include "wm_common.h"

typedef struct
{
    uint16_t width;
    uint16_t height;
    const uint8_t *pixels;
    const uint16_t *palette;
} wm_indexed_image_t;

typedef struct
{
    uint8_t width;
    uint8_t height;
    uint8_t glyph_count;
    /* Each character code is followed by whole rows, bit 0 at the left. */
    const uint8_t *glyphs;
} wm_bitmap_font_t;

extern const wm_indexed_image_t wm_splash_image;
extern const wm_indexed_image_t wm_ammeter_image;
extern const wm_bitmap_font_t wm_font_5x10;
extern const wm_bitmap_font_t wm_font_7x14;
extern const wm_bitmap_font_t wm_font_8x16;
extern const wm_bitmap_font_t wm_font_10x20;

#endif /* WM150_DATA_LCD_ASSETS_H */
