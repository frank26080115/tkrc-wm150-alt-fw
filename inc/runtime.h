#ifndef WM150_RUNTIME_H
#define WM150_RUNTIME_H

/* Live WM150 meter. Public requests and reads are foreground only.
 * DMA calls the callbacks in middle/adc.h. SysTick supervises progress. */
#include "meter_model.h"
#include "meter_session.h"
#include "middle/ppm.h"

typedef enum
{
    WM_INTERACTIVE,
    WM_LOG_CSV,
    WM_ADC_CSV,
    WM_FAST
} wm_stream_t;

typedef struct
{
    wm_snapshot_t meter;
    ppm_status_t  pwm;
    wm_stream_t   stream;
    uint32_t      now_ms, elapsed_ms;
    uint32_t      adc_faults;
    uint32_t      pairs, dropped, discarded;
    uint8_t       ranks;      /* Armed table length, zero while stopped. */
    uint8_t       fresh_mask; /* Bits use the physical WM_RANK_* numbering. */
    bool          large;
    bool          ready; /* Presentation has finished. */
    bool          busy;  /* Capture, storage or an unclaimed result. */
} wm_runtime_snapshot_t;

typedef struct
{
    bool              capture; /* Otherwise a storage operation. */
    bool              ok;      /* Save success requires a verified write and restart. */
    wm_store_result_t storage;
    bool              restarted;
} wm_completion_t;

void runtime_boot(void);
void runtime_poll(void);
void runtime_tick_isr(uint32_t now_ms);

void runtime_snapshot(wm_runtime_snapshot_t* out);
void runtime_session(wm_session_t* out);
bool runtime_history(const wm_history_cursor_t* cursor, unsigned age, uint16_t pair_q4[WM_CHANNEL_COUNT]);

/* A true request queues one operation. Take its completion exactly once.
 * Capture statistics remain in the session until the next capture.
 * A/B and ordinary zero pause PWM, capture meter + both stream rates,
 * and restore meter operation before publication. Zero shift and
 * slow_sample use only the meter. A lost terminal discards its result. */
bool runtime_capture(wm_channel_t channel, wm_point_t point, uint32_t value);
bool runtime_slow_sample(void);
bool runtime_save(wm_save_action_t action);
bool runtime_take_completion(wm_completion_t* result);
bool runtime_set_reference(wm_channel_t channel, wm_point_t point, wm_reference_t reference);
bool runtime_clear(wm_channel_t channel, wm_point_t point);
bool runtime_cancel(void);
bool runtime_layout(wm_font_policy_t policy);
bool runtime_set_pwm(int32_t width_us);

/* Replacing a CSV stream discards its window. Only a matching stop succeeds.
 * WM_FAST latches immediately. The caller must abandon further input parsing.
 * On session loss abandon pending transport buffers and notify the runtime. */
wm_stream_t runtime_stream(void);
/* Pass zero for CSV or the build default, otherwise a supported pair rate. */
bool     runtime_start_stream(wm_stream_t stream, uint32_t fast_hz);
uint32_t runtime_fast_hz(void); /* Latched rate, zero before fast entry. */
bool     runtime_stop_stream(wm_stream_t stream);
void     runtime_session_lost(void);
bool     runtime_log_close(wm_log_window_t* window);
unsigned runtime_fast_available(void);
size_t   runtime_fast_read(uint8_t* out, size_t capacity);

#endif /* WM150_RUNTIME_H */
