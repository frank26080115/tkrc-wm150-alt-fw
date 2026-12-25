#ifndef WM150_TYPES_H
#define WM150_TYPES_H

/* Shared measurement snapshot and the two stock flash record formats. */
#include "wm_common.h"
#include "wm_consts.h"

typedef struct
{
    uint32_t voltage_mv;
    uint32_t aux_voltage_mv;
    uint32_t current_ma;
    uint32_t power_mw;
    uint32_t peak_current_deciamps;
    uint32_t peak_power_mw;
    uint32_t capacity_mah;
    uint32_t energy_mwh;
    uint32_t elapsed_ms;
    uint16_t pulse_width_us;
    bool startup_guard;
    uint16_t history_index;  /* Next slot to write, in deciamps. */
    uint16_t history[WM_HISTORY_LENGTH];
} wm_measurements_t;

/* Current and voltage points are sums of 64 conversions. Knob endpoints
 * are averages. Preserve fields whose purpose is still unknown. */
typedef struct
{
    uint32_t current_zero;
    uint32_t current_5a;
    uint32_t unknown_08;
    uint32_t current_10a;
    uint32_t voltage_at_5a;
    uint32_t unknown_14[2];
    uint32_t upper_span;
    uint32_t unknown_20;
    int32_t upper_intercept;
    uint32_t unknown_28;
    uint16_t knob_min;
    uint16_t knob_max;
    uint16_t board_id[4];
    uint16_t stage;
    uint16_t unknown_3a;
} wm_calibration_t;

typedef struct
{
    uint16_t unknown_00;
    uint16_t unknown_02;
    uint16_t tone;
    uint16_t low_voltage_mv;
    uint16_t language;
    uint16_t unknown_0a[4];
    uint16_t marker;
} wm_config_t;

#endif /* WM150_TYPES_H */
