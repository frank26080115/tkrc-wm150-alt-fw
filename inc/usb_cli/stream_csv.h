#ifndef WM150_STREAM_CSV_H
#define WM150_STREAM_CSV_H

/* Foreground CSV encoders for the two normal-mode USB streams. */
#include "meter_model.h"

#define WM_CSV_CAPACITY 128U

/* Return one complete row's byte count including CRLF, without a trailing
 * NUL. A missing window or stale snapshot produces zero bytes. */
size_t wm_csv_measurement(uint8_t out[WM_CSV_CAPACITY], const wm_log_window_t* window);
size_t wm_csv_adc(uint8_t out[WM_CSV_CAPACITY], uint32_t now_ms, const wm_snapshot_t* snapshot);

#endif /* WM150_STREAM_CSV_H */
