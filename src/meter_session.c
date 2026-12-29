/*
 * The settings in use can differ from the ones saved in flash. This file keeps track of both
 * so a user can adjust a calibration, inspect the result and either save or cancel the
 * changes. When a command needs a fresh measurement, it collects samples as they arrive and
 * reports when the average is ready. That lets the rest of the meter keep running while the
 * user holds a steady voltage or load.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "meter_session.h"

/* Round up to whole 105 us scans. A calibration point needs 953 scans
 * for 100 ms. slow_sample needs 9,524 for one second. Counting in the
 * ADC interrupt keeps a busy display from extending the measurement. */
#define CAPTURE_SCANS ((100000U + WM_FULL_SCAN_US - 1U) / WM_FULL_SCAN_US)
#define SLOW_SCANS    ((1000000U + WM_FULL_SCAN_US - 1U) / WM_FULL_SCAN_US)
_Static_assert(SLOW_SCANS <= UINT16_MAX && SLOW_SCANS <= UINT32_MAX / WM_ADC_FULL_SCALE, "Capture counters too small");

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static void accumulate(wm_capture_stats_t* stats, uint16_t code);
static bool editable(const wm_session_t* s);
static bool valid_point(wm_channel_t channel, wm_point_t point);
static bool set_point(wm_session_t*   s,
                      wm_channel_t    channel,
                      wm_point_t      point,
                      uint32_t        value,
                      uint16_t        adc_q4,
                      bool            present,
                      const uint16_t* fast_q4);
static bool shift_reference(wm_reference_t* ref, int32_t delta_q4);
static bool preview(wm_session_t* s, const wm_settings_t* candidate);

// -----------------------------------------------------------------------------
// Boot and storage
// -----------------------------------------------------------------------------

wm_store_result_t wm_session_boot(wm_session_t* s)
{
    wm_store_result_t status = wm_store_boot(&s->store);
    s->capture               = (wm_capture_t){0};
    /* Both defaults and decoded records have already passed validation. */
    s->working = s->store.committed;
    wm_curves_prepare(&s->curves, &s->working);
    return status;
}

wm_store_result_t wm_session_write(wm_session_t* s, wm_save_action_t action)
{
    if (s->capture.state != WM_CAPTURE_IDLE)
    {
        return WM_STORE_BUSY;
    }
    if (s->store.destroyed)
    {
        return WM_STORE_DESTROYED;
    }

    /* Never persist an unrelated preview. Keep using the current curves
     * after destruction, even though the committed copy is now invalid. */
    wm_settings_t candidate = s->store.committed;
    switch (action)
    {
    case WM_SAVE_CALIBRATION:
        candidate             = s->working;
        candidate.font_policy = s->store.committed.font_policy;
        break;
    case WM_SAVE_LAYOUT:
        candidate.font_policy = s->working.font_policy;
        break;
    case WM_DESTROY_SETTINGS:
        return wm_store_destroy(&s->store);
    default:
        return WM_STORE_INVALID;
    }
    return wm_store_save(&s->store, &candidate);
}

// -----------------------------------------------------------------------------
// Capture exchange with acquisition
// -----------------------------------------------------------------------------

bool wm_capture_start(wm_session_t* s, wm_channel_t channel, wm_point_t point, uint32_t value)
{
    /* Both zero commands measure a zero input. Only A and B need a nonzero
     * reference from the user. Keep the original command so set_point() knows
     * whether to move the other points too. */
    wm_point_t target = point == WM_POINT_ZERO_SHIFT ? WM_POINT_ZERO : point;
    if (!editable(s) || !valid_point(channel, target) || (target == WM_POINT_ZERO) != (value == 0))
    {
        return false;
    }
    s->capture = (wm_capture_t){.state = WM_CAPTURE_RUNNING, .channel = channel, .point = point, .value = value};
    s->capture.raw[channel].minimum = UINT16_MAX;
    return true;
}

bool wm_slow_sample_start(wm_session_t* s)
{
    if (s->capture.state != WM_CAPTURE_IDLE)
    {
        return false;
    }
    s->capture                         = (wm_capture_t){.state = WM_CAPTURE_RUNNING, .paired = true};
    s->capture.raw[WM_VOLTAGE].minimum = UINT16_MAX;
    s->capture.raw[WM_CURRENT].minimum = UINT16_MAX;
    return true;
}

void wm_capture_sample(wm_session_t* s, const uint16_t scan[WM_RANK_COUNT])
{
    wm_capture_t* capture = &s->capture;
    if (capture->state != WM_CAPTURE_RUNNING)
    {
        return;
    }

    if (capture->paired)
    {
        accumulate(&capture->raw[WM_VOLTAGE], scan[WM_RANK_VOLTAGE]);
        accumulate(&capture->raw[WM_CURRENT], scan[WM_RANK_CURRENT]);
    }
    else
    {
        uint16_t code = scan[capture->channel == WM_CURRENT ? WM_RANK_CURRENT : WM_RANK_VOLTAGE];
        accumulate(&capture->raw[capture->channel], code);
        /* At the ADC ceiling we cannot tell how far the signal went above range.
         * Reject that calibration point. A paired slow_sample still reports the
         * range so the operator can see the clipping. */
        if (code >= WM_ADC_FULL_SCALE)
        {
            capture->state = WM_CAPTURE_FAILED;
            return;
        }
    }
    /* Count once per scan even when both channels were requested. Setting
     * READY makes subsequent calls return at the top, preserving exactly
     * this many readings until the main loop can process them. */
    if (++capture->count == (capture->paired ? SLOW_SCANS : CAPTURE_SCANS))
    {
        capture->state = WM_CAPTURE_READY;
    }
}

static void accumulate(wm_capture_stats_t* stats, uint16_t code)
{
    stats->sum += code;
    if (code < stats->minimum)
    {
        stats->minimum = code;
    }
    if (code > stats->maximum)
    {
        stats->maximum = code;
    }
}

uint16_t wm_capture_mean_q4(const wm_capture_t* capture, wm_channel_t channel)
{
    uint64_t sum = capture->raw[channel].sum;
    return capture->count ? (sum * 16U + capture->count / 2U) / capture->count : 0;
}

bool wm_capture_finish(wm_session_t* s)
{
    wm_capture_t* capture = &s->capture;
    if (capture->state == WM_CAPTURE_FAILED)
    {
        wm_capture_abort(s);
        return false;
    }
    if (capture->state != WM_CAPTURE_READY)
    {
        return false;
    }

    capture->state = WM_CAPTURE_IDLE;
    if (capture->paired)
    {
        /* slow_sample uses the two raw totals directly for its report.
         * It has no known reference value to put into a calibration curve. */
        return true;
    }
    /* The fast means were calculated as each rate finished. Convert the
     * normal total here and apply all available readings as one edit.
     * If any curve would be invalid, set_point() rejects the whole edit. */
    return set_point(s,
                     capture->channel,
                     capture->point,
                     capture->value,
                     wm_capture_mean_q4(capture, capture->channel),
                     true,
                     capture->has_fast ? capture->fast_q4 : NULL);
}

void wm_capture_abort(wm_session_t* s)
{
    s->capture.state = WM_CAPTURE_IDLE;
}

// -----------------------------------------------------------------------------
// Working copy
// -----------------------------------------------------------------------------

bool wm_session_set_reference(wm_session_t* s, wm_channel_t channel, wm_point_t point, wm_reference_t reference)
{
    return editable(s) && valid_point(channel, point) && point != WM_POINT_ZERO && reference.value &&
           reference.adc_q4 && reference.adc_q4 < WM_ADC_Q4_MAX &&
           set_point(s, channel, point, reference.value, reference.adc_q4, true, NULL);
}

bool wm_session_clear(wm_session_t* s, wm_channel_t channel, wm_point_t point)
{
    return editable(s) && valid_point(channel, point) && set_point(s, channel, point, 0, 0, false, NULL);
}

bool wm_session_cancel(wm_session_t* s)
{
    if (!editable(s))
    {
        return false;
    }
    /* calib_cancel undoes only calibration edits. Preserve the font choice even if
     * it has not yet been saved. */
    wm_settings_t restored = s->store.committed;
    restored.font_policy   = s->working.font_policy;
    return preview(s, &restored);
}

bool wm_session_calibration_dirty(const wm_session_t* s)
{
    /* Compare values only. RAM structs may contain padding. */
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        for (unsigned mode = 0; mode < WM_CAL_COUNT; ++mode)
        {
            wm_channel_cal_t a = wm_calibration_points(&s->working, i, mode);
            wm_channel_cal_t b = wm_calibration_points(&s->store.committed, i, mode);
            if (a.has_zero != b.has_zero || a.zero_q4 != b.zero_q4 || a.a.value != b.a.value ||
                a.a.adc_q4 != b.a.adc_q4 || a.b.value != b.b.value || a.b.adc_q4 != b.b.adc_q4)
            {
                return true;
            }
        }
    }
    return s->working.fast_dual != s->store.committed.fast_dual;
}

bool wm_session_stage_layout(wm_session_t* s, wm_font_policy_t policy)
{
    if (!editable(s) || (unsigned)policy > WM_FONT_LARGE)
    {
        return false;
    }
    s->working.font_policy = policy;
    return true;
}

// -----------------------------------------------------------------------------
// Validation and preview
// -----------------------------------------------------------------------------

static bool editable(const wm_session_t* s)
{
    return !s->store.destroyed && s->capture.state == WM_CAPTURE_IDLE;
}

static bool valid_point(wm_channel_t channel, wm_point_t point)
{
    return (unsigned)channel < WM_CHANNEL_COUNT && (unsigned)point <= WM_POINT_B;
}

static bool set_point(wm_session_t*   s,
                      wm_channel_t    channel,
                      wm_point_t      point,
                      uint32_t        value,
                      uint16_t        adc_q4,
                      bool            present,
                      const uint16_t* fast_q4)
{
    /* Apply the edit to a copy. For example, if shifting A succeeds but B would go
     * out of range, the original zero, A and B must all survive. */
    wm_settings_t     candidate = s->working;
    wm_channel_cal_t* cal       = &candidate.channel[channel];
    if (point == WM_POINT_ZERO || point == WM_POINT_ZERO_SHIFT)
    {
        if (point == WM_POINT_ZERO_SHIFT)
        {
            /* If zero moves from 99 to 101 counts, add 2 counts to A and B
             * as well. Their mA or mV values stay the same, preserving both
             * slopes. A cleared zero starts at 0. Reject an out-of-range
             * shift because clipping just one point would change the gain. */
            int32_t delta = (int32_t)adc_q4 - cal->zero_q4;
            if (!shift_reference(&cal->a, delta) || !shift_reference(&cal->b, delta))
            {
                return false;
            }
        }
        cal->has_zero = present;
        cal->zero_q4  = adc_q4;
    }
    else
    {
        wm_reference_t* ref = point == WM_POINT_A ? &cal->a : &cal->b;
        *ref                = (wm_reference_t){value, adc_q4};
    }
    /* A live capture provides both fast readings. Clearing a point removes
     * both. A manual reference or zero_shift only describes the normal
     * scan, so leave the fast points alone in those cases. */
    if (fast_q4 || !present)
    {
        /* A firmware change can switch between one and two converters.
         * Start a fresh set of fast points so the PC never combines
         * readings taken with different ADC setups. */
        if (fast_q4 && candidate.fast_dual != WM_FAST_DUAL_ADC)
        {
            for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
            {
                candidate.fast[i] = (wm_fast_cal_t){0};
            }
        }
        wm_fast_cal_t* f     = &candidate.fast[channel];
        uint16_t*      codes = f->zero_q4;
        if (point == WM_POINT_ZERO)
        {
            f->has_zero = present;
        }
        else
        {
            wm_fast_reference_t* ref = point == WM_POINT_A ? &f->a : &f->b;
            ref->value               = value;
            codes                    = ref->adc_q4;
        }
        codes[0]            = present ? fast_q4[0] : 0;
        codes[1]            = present ? fast_q4[1] : 0;
        candidate.fast_dual = present ? WM_FAST_DUAL_ADC : candidate.fast_dual && wm_has_fast_calibration(&candidate);
    }
    return preview(s, &candidate);
}

static bool shift_reference(wm_reference_t* ref, int32_t delta_q4)
{
    if (!ref->value)
    {
        return true;
    }
    int32_t code = (int32_t)ref->adc_q4 + delta_q4;
    if (code <= 0 || code > (int32_t)WM_ADC_Q4_MAX)
    {
        return false;
    }
    ref->adc_q4 = (uint16_t)code;
    return true;
}

static bool preview(wm_session_t* s, const wm_settings_t* candidate)
{
    if (!wm_curves_prepare(&s->curves, candidate))
    {
        return false;
    }
    s->working = *candidate;
    return true;
}
