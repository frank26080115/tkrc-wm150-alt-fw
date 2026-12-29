#ifndef WM150_METER_MODEL_H
#define WM150_METER_MODEL_H

/* Normal-mode meter. Feed one validated, complete scan at a time. Times
 * are unsigned millisecond ticks, including wrap, from the same clock. */
#include "meter_curve.h"

#define WM_HISTORY_SLOTS     328U
#define WM_HISTORY_PERIOD_MS 25U
#define WM_HISTORY_GAP       UINT16_MAX
#define WM_MA_US_PER_MAH     UINT64_C(3600000000)
#define WM_UW_US_PER_WH      UINT64_C(3600000000000000)

typedef struct
{
    uint32_t writes;
    uint16_t next;
    uint16_t count;                  /* Includes marked gaps. */
    uint32_t peak[WM_CHANNEL_COUNT]; /* mA and mV at insertion, for plot scales. */
} wm_history_cursor_t;

typedef struct
{
    uint64_t            charge_ma_us;
    uint64_t            energy_remainder_uw_us; /* Fraction of the next whole Wh. */
    uint32_t            energy_wh;
    uint32_t            sequence;
    uint32_t            sample_ms;
    uint32_t            revision;
    uint32_t            filtered_q16[WM_RANK_COUNT];
    uint16_t            raw_knob;
    bool                fresh;
    bool                charge_overflow;
    wm_history_cursor_t history;
    wm_curves_t         curves;
} wm_snapshot_t;

typedef struct
{
    uint32_t voltage_mv;
    uint32_t current_ma;
    uint32_t power_mw;
} wm_live_values_t;

typedef struct
{
    int16_t  minimum, maximum;
    uint32_t sum, count;
} wm_raw_stats_t;

typedef struct
{
    uint64_t       charge_ma_us;
    uint64_t       energy_remainder_uw_us;
    uint32_t       energy_wh;
    uint32_t       millis;
    uint16_t       pwm_us; /* Command at window close, zero when disabled. */
    uint32_t       revision;
    wm_raw_stats_t raw[WM_CHANNEL_COUNT];
    wm_curves_t    curves;
} wm_log_window_t;

typedef struct
{
    uint32_t mean, minimum, maximum; /* mA or mV */
} wm_log_values_t;

typedef struct
{
    wm_snapshot_t  latest;
    uint32_t       residue[WM_RANK_COUNT];
    uint32_t       history_ms;
    uint16_t       history_q4[WM_CHANNEL_COUNT][WM_HISTORY_SLOTS];
    wm_raw_stats_t raw[WM_CHANNEL_COUNT];
    bool           filters_seeded; /* Freshness can lapse during a settings save. */
    bool           logging;
    bool           invalid_window;
} wm_model_t;

/* One writer. Initialize with the acquisition start tick. On a known
 * interruption, call gap with the resume tick before the next valid scan.
 * A false scan result has marked a gap and must be treated as a fault. */
void wm_model_init(wm_model_t* model, const wm_curves_t* curves, uint32_t start_ms);
bool wm_model_scan(wm_model_t* model, const uint16_t scan[WM_RANK_COUNT], uint32_t now_ms);
void wm_model_gap(wm_model_t* model, uint32_t now_ms);

/* Between scans, briefly exclude the writer for apply, snapshot and log
 * operations. Prepare curves and convert snapshots/windows outside that lock. */
void wm_model_apply(wm_model_t* model, const wm_curves_t* curves);
void wm_model_snapshot(const wm_model_t* model, wm_snapshot_t* snapshot);
void wm_log_start(wm_model_t* model);
void wm_log_stop(wm_model_t* model);
/* Close only when ready to emit. False means no row to send. */
bool            wm_log_close(wm_model_t* model, uint32_t now_ms, uint16_t pwm_us, wm_log_window_t* window);
wm_log_values_t wm_log_values(const wm_log_window_t* window, wm_channel_t channel);

uint16_t         wm_filtered_adc(const wm_snapshot_t* snapshot, wm_rank_t rank);
uint16_t         wm_filtered_q4(const wm_snapshot_t* snapshot, wm_rank_t rank);
wm_live_values_t wm_live_values(const wm_snapshot_t* snapshot);

/* Age zero is newest. Read from a captured cursor without copying the ring.
 * After rendering, compare with a second snapshot before submitting pixels. */
bool wm_history_read(const wm_model_t*          model,
                     const wm_history_cursor_t* cursor,
                     unsigned                   age,
                     uint16_t                   pair_q4[WM_CHANNEL_COUNT]);
bool wm_history_intact(const wm_snapshot_t* start, const wm_snapshot_t* end, unsigned width);

#endif /* WM150_METER_MODEL_H */
