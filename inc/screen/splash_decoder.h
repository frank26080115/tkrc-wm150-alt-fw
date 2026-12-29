/* Stream one generated RGB565 splash to a synchronous row consumer. */
#ifndef WM150_SPLASH_DECODER_H
#define WM150_SPLASH_DECODER_H

#include <stdbool.h>
#include "data/splash_data.h"

/* The decoder reuses one row. Consume it before returning from the callback. */
typedef void (*splash_row_writer_t)(const uint16_t row[WM_SPLASH_WIDTH]);

/* Invalid records return false before any rows are emitted. */
bool splash_decode(const wm_splash_asset_t* asset, splash_row_writer_t write_row);

#endif /* WM150_SPLASH_DECODER_H */
