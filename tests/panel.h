#ifndef WM150_TEST_PANEL_H
#define WM150_TEST_PANEL_H

/* RGB565 panel at the asynchronous LCD boundary. Hold the DMA source or
 * the last SPI bit independently to exercise arbitration and recovery. */
#include <stdbool.h>
#include <stdint.h>

#include "data/meter_fonts.h"

extern uint16_t panel_pixels[240][320];
extern unsigned panel_windows, panel_words, panel_rows;
extern bool panel_busy, panel_hold, panel_shifting, panel_error;

void panel_reset(void);
void panel_expect_roboto(unsigned x, unsigned baseline, const char *text,
                         const wm_aa_font_t *font, uint16_t color);
void panel_expect_text(unsigned x, unsigned y, const char *text, const wm_bitmap_font_t *font,
                       unsigned scale, uint16_t color);
void panel_expect_fast(void);

#endif /* WM150_TEST_PANEL_H */
