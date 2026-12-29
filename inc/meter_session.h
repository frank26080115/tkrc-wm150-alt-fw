#ifndef WM150_METER_SESSION_H
#define WM150_METER_SESSION_H

/* Foreground calibration and layout edits. No dependency on the CLI, LCD
 * or USB. Flash changes only on boot repair or an explicit save/reset. */
#include "meter_curve.h"
#include "settings_store.h"

typedef enum
{
    WM_POINT_ZERO,
    WM_POINT_A,
    WM_POINT_B,
    WM_POINT_ZERO_SHIFT /* Capture only. Translate existing A and B with zero. */
} wm_point_t;

typedef enum
{
    WM_SAVE_CALIBRATION,
    WM_SAVE_LAYOUT,
    WM_DESTROY_SETTINGS
} wm_save_action_t;

/* This state belongs to the normal scan collector. For a three-mode
 * calibration the runtime also tracks cal.mode to decide when it can
 * finish the command. A fault at any stage can still change READY to FAILED. */
typedef enum
{
    WM_CAPTURE_IDLE,    /* No readings requested. The last result may still be displayed. */
    WM_CAPTURE_RUNNING, /* wm_capture_sample() adds normal scans to raw[]. */
    WM_CAPTURE_READY,   /* The normal sample set is complete and no longer changes. */
    WM_CAPTURE_FAILED   /* Discard the point, even if some measurements succeeded. */
} wm_capture_state_t;

typedef struct
{
    uint32_t sum;
    uint16_t minimum, maximum;
} wm_capture_stats_t;

typedef struct
{
    wm_capture_state_t state;
    bool               paired; /* One-second read-only capture. Otherwise edit one point. */
    wm_channel_t       channel;
    wm_point_t         point;
    uint32_t           value; /* mA or mV, zero only for a zero point */
    uint16_t           count;     /* Number of normal scans accumulated in raw[]. */
    wm_capture_stats_t raw[WM_CHANNEL_COUNT];
    uint16_t           fast_q4[2]; /* Means for the selected channel at 10 and 100 kHz. */
    bool               has_fast;   /* Both means are present, even if either is zero. */
} wm_capture_t;

typedef struct
{
    wm_store_t    store;
    wm_settings_t working;
    wm_curves_t   curves;
    wm_capture_t  capture;
} wm_session_t;

/* Boot before starting acquisition. All storage outcomes supply curves. */
wm_store_result_t wm_session_boot(wm_session_t* session);

/* Start only when interactive. Exclude the scan writer for start, abort and
 * state reads. Reject stream starts until capture.state returns to IDLE.
 * Feed each complete normal scan once. Abort on a gap or session loss. */
bool     wm_capture_start(wm_session_t* session, wm_channel_t channel, wm_point_t point, uint32_t value);
bool     wm_slow_sample_start(wm_session_t* session);
void     wm_capture_sample(wm_session_t* session, const uint16_t scan[WM_RANK_COUNT]);
void     wm_capture_abort(wm_session_t* session);
uint16_t wm_capture_mean_q4(const wm_capture_t* capture, wm_channel_t channel);

/* Foreground only. Finish once READY or FAILED. The observed span remains
 * in capture until the next request. Publish curve edits with wm_model_apply
 * between scans before replying. A paired capture never edits the curves. */
bool wm_capture_finish(wm_session_t* session);
bool wm_session_set_reference(wm_session_t* session, wm_channel_t channel, wm_point_t point, wm_reference_t reference);
bool wm_session_clear(wm_session_t* session, wm_channel_t channel, wm_point_t point);
bool wm_session_cancel(wm_session_t* session);
bool wm_session_calibration_dirty(const wm_session_t* session);
bool wm_session_stage_layout(wm_session_t* session, wm_font_policy_t policy);

/* Only while streams are idle, LCD drained and acquisition paused. Resume
 * even on failure. The return status and store.health may differ when a
 * programming error occurs after the new generation reached flash. */
wm_store_result_t wm_session_write(wm_session_t* session, wm_save_action_t action);

#endif /* WM150_METER_SESSION_H */
