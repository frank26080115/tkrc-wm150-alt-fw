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
    WM_POINT_B
} wm_point_t;

typedef enum
{
    WM_SAVE_CALIBRATION,
    WM_SAVE_LAYOUT,
    WM_DESTROY_SETTINGS
} wm_save_action_t;

typedef enum
{
    WM_CAPTURE_IDLE,
    WM_CAPTURE_RUNNING,
    WM_CAPTURE_READY,
    WM_CAPTURE_FAILED
} wm_capture_state_t;

typedef struct
{
    wm_capture_state_t state;
    wm_channel_t channel;
    wm_point_t point;
    uint32_t value; /* mA or mV, zero only for a zero point */
    uint32_t sum;
    uint16_t count, minimum, maximum;
} wm_capture_t;

typedef struct
{
    wm_store_t store;
    wm_settings_t working;
    wm_curves_t curves;
    wm_capture_t capture;
} wm_session_t;

/* Boot before starting acquisition. All storage outcomes supply curves. */
wm_store_result_t wm_session_boot(wm_session_t *session);

/* Start only when interactive. Exclude the scan writer for start, abort and
 * state reads. Reject stream starts until capture.state returns to IDLE.
 * Feed each complete normal scan once. Abort on a gap or session loss. */
bool wm_capture_start(wm_session_t *session, wm_channel_t channel, wm_point_t point,
                      uint32_t value);
void wm_capture_sample(wm_session_t *session, const uint16_t scan[WM_RANK_COUNT]);
void wm_capture_abort(wm_session_t *session);

/* Foreground only. Finish once READY or FAILED. The observed span remains
 * in capture until the next request. On successful finish, clear or cancel,
 * publish session.curves with wm_model_apply between scans before replying. */
bool wm_capture_finish(wm_session_t *session);
bool wm_session_clear(wm_session_t *session, wm_channel_t channel, wm_point_t point);
bool wm_session_cancel(wm_session_t *session);
bool wm_session_calibration_dirty(const wm_session_t *session);
bool wm_session_stage_layout(wm_session_t *session, wm_font_policy_t policy);

/* Only while streams are idle, LCD drained and acquisition paused. Resume
 * even on failure. The return status and store.health may differ when a
 * programming error occurs after the new generation reached flash. */
wm_store_result_t wm_session_write(wm_session_t *session, wm_save_action_t action);

#endif /* WM150_METER_SESSION_H */
