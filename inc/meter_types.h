#ifndef WM150_METER_TYPES_H
#define WM150_METER_TYPES_H

/* Shared units for the meter model and versioned settings. These RAM types
 * are independent of both the flash encoding and the stock calibration. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wm_consts.h"

#define WM_ADC_Q4_MAX   (WM_ADC_FULL_SCALE * 16U)
#define WM_FULL_SCAN_US 105U

/* Zero-based offsets in a complete normal scan. The fast path bypasses
 * this model and never presents a partial scan to it. */
typedef enum
{
    WM_RANK_AUX,
    WM_RANK_VOLTAGE,
    WM_RANK_CURRENT,
    WM_RANK_UNKNOWN,
    WM_RANK_KNOB,
    WM_RANK_COUNT
} wm_rank_t;

/* These indices select the two calibration records in memory and flash.
 * They differ from the five input positions above and from the order of
 * the fast data on USB, which sends voltage first. */
typedef enum
{
    WM_CURRENT,
    WM_VOLTAGE,
    WM_CHANNEL_COUNT
} wm_channel_t;

typedef enum
{
    WM_FONT_RANDOM,
    WM_FONT_KNOB,
    WM_FONT_SMALL,
    WM_FONT_LARGE
} wm_font_policy_t;

typedef struct
{
    uint32_t value;  /* mA for current, mV for voltage */
    uint16_t adc_q4; /* ADC counts times 16 */
} wm_reference_t;

typedef struct
{
    wm_reference_t a, b; /* Both fields zero denotes an absent reference. */
    uint16_t       zero_q4;
    bool           has_zero; /* A measured zero code can itself be zero. */
} wm_channel_cal_t;

/* Both stream rates share the applied reference, independent of the normal
 * scan. Paired codes are always [10 kHz, 100 kHz]. */
typedef struct
{
    uint32_t value;
    uint16_t adc_q4[2];
} wm_fast_reference_t;

typedef struct
{
    wm_fast_reference_t a, b; /* Absent when value and both codes are zero. */
    uint16_t            zero_q4[2];
    bool                has_zero;
} wm_fast_cal_t;

typedef struct
{
    wm_channel_cal_t channel[WM_CHANNEL_COUNT];
    wm_fast_cal_t    fast[WM_CHANNEL_COUNT];
    uint8_t          font_policy;
    bool             fast_dual; /* ADC arrangement for the stored stream samples. */
} wm_settings_t;

#endif /* WM150_METER_TYPES_H */
