#ifndef WM150_DATA_METER_FONTS_H
#define WM150_DATA_METER_FONTS_H

/* Flash-resident subsets for the two meter layouts. Roboto masks start
 * each glyph on a byte boundary, MSB first, without padding between rows. */
#include "wm_common.h"

#if WM_COMPACT_FONTS
#define WM_MASK_LEVELS 2
#else
#define WM_MASK_LEVELS 16
#endif

typedef struct
{
    uint8_t width;
    uint8_t height;
    uint8_t glyph_count;
    /* Each character code is followed by whole rows, bit 0 at the left. */
    const uint8_t *glyphs;
} wm_bitmap_font_t;

typedef struct
{
    uint16_t offset;
    uint8_t width, height, advance;
    int8_t left, top;  /* Relative to the pen position on the baseline. */
} wm_mask_glyph_t;

typedef struct
{
    const char *codes;
    const wm_mask_glyph_t *glyphs;
    const uint8_t *pixels;
#if WM_COMPACT_FONTS
    uint8_t scale;  /* Both sizes share the same one-bit masks and metrics. */
#endif
} wm_mask_font_t;

extern const wm_mask_font_t wm_roboto_16;
extern const wm_mask_font_t wm_roboto_large;
extern const wm_bitmap_font_t wm_unscii_8;

#endif /* WM150_DATA_METER_FONTS_H */
