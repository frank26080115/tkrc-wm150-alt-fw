/* Working and durable meter settings, including nonblocking point capture. */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "meter_session.h"

/* Cover 100 ms with complete scans, independent of foreground latency. */
#define CAPTURE_SCANS ((100000U + WM_FULL_SCAN_US - 1U) / WM_FULL_SCAN_US)
_Static_assert(CAPTURE_SCANS <= UINT16_MAX && CAPTURE_SCANS * WM_ADC_FULL_SCALE <= UINT32_MAX,
               "Capture counters too small");

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static bool editable(const wm_session_t *s);
static bool valid_point(wm_channel_t channel, wm_point_t point);
static bool set_point(wm_session_t *s, wm_channel_t channel, wm_point_t point,
                      uint32_t value, uint16_t adc_q4, bool present);
static bool preview(wm_session_t *s, const wm_settings_t *candidate);

// -----------------------------------------------------------------------------
// Boot and storage
// -----------------------------------------------------------------------------

wm_store_result_t wm_session_boot(wm_session_t *s)
{
    wm_store_result_t status = wm_store_boot(&s->store);
    s->capture = (wm_capture_t){0};
    /* Both defaults and decoded records have already passed validation. */
    s->working = s->store.committed;
    wm_curves_prepare(&s->curves, &s->working);
    return status;
}

wm_store_result_t wm_session_write(wm_session_t *s, wm_save_action_t action)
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
        candidate = s->working;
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

bool wm_capture_start(wm_session_t *s, wm_channel_t channel, wm_point_t point, uint32_t value)
{
    if (!editable(s) || !valid_point(channel, point) || (point == WM_POINT_ZERO) != (value == 0))
    {
        return false;
    }
    s->capture = (wm_capture_t){
        .state = WM_CAPTURE_RUNNING, .channel = channel, .point = point,
        .value = value, .minimum = UINT16_MAX
    };
    return true;
}

void wm_capture_sample(wm_session_t *s, const uint16_t scan[WM_RANK_COUNT])
{
    wm_capture_t *capture = &s->capture;
    if (capture->state != WM_CAPTURE_RUNNING)
    {
        return;
    }

    uint16_t code = scan[capture->channel == WM_CURRENT ? WM_RANK_CURRENT : WM_RANK_VOLTAGE];
    if (code < capture->minimum)
    {
        capture->minimum = code;
    }
    if (code > capture->maximum)
    {
        capture->maximum = code;
    }
    if (code >= WM_ADC_FULL_SCALE)
    {
        capture->state = WM_CAPTURE_FAILED;
        return;
    }
    capture->sum += code;
    if (++capture->count == CAPTURE_SCANS)
    {
        capture->state = WM_CAPTURE_READY;
    }
}

bool wm_capture_finish(wm_session_t *s)
{
    wm_capture_t *capture = &s->capture;
    if (capture->state == WM_CAPTURE_FAILED)
    {
        wm_capture_abort(s);
        return false;
    }
    if (capture->state != WM_CAPTURE_READY)
    {
        return false;
    }

    uint16_t adc_q4 = ((uint64_t)capture->sum * 16U + capture->count / 2U) / capture->count;
    bool ok = set_point(s, capture->channel, capture->point, capture->value, adc_q4, true);
    capture->state = WM_CAPTURE_IDLE;
    return ok;
}

void wm_capture_abort(wm_session_t *s)
{
    s->capture.state = WM_CAPTURE_IDLE;
}

// -----------------------------------------------------------------------------
// Working copy
// -----------------------------------------------------------------------------

bool wm_session_clear(wm_session_t *s, wm_channel_t channel, wm_point_t point)
{
    return editable(s) && valid_point(channel, point) && set_point(s, channel, point, 0, 0, false);
}

bool wm_session_cancel(wm_session_t *s)
{
    if (!editable(s))
    {
        return false;
    }
    wm_settings_t restored = s->store.committed;
    restored.font_policy = s->working.font_policy;
    return preview(s, &restored);
}

bool wm_session_calibration_dirty(const wm_session_t *s)
{
    /* Compare values only. RAM structs may contain padding. */
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        const wm_channel_cal_t *a = &s->working.channel[i];
        const wm_channel_cal_t *b = &s->store.committed.channel[i];
        if (a->has_zero != b->has_zero || a->zero_q4 != b->zero_q4 ||
            a->a.value != b->a.value || a->a.adc_q4 != b->a.adc_q4 ||
            a->b.value != b->b.value || a->b.adc_q4 != b->b.adc_q4)
        {
            return true;
        }
    }
    return false;
}

bool wm_session_stage_layout(wm_session_t *s, wm_font_policy_t policy)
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

static bool editable(const wm_session_t *s)
{
    return !s->store.destroyed && s->capture.state == WM_CAPTURE_IDLE;
}

static bool valid_point(wm_channel_t channel, wm_point_t point)
{
    return (unsigned)channel < WM_CHANNEL_COUNT && (unsigned)point <= WM_POINT_B;
}

static bool set_point(wm_session_t *s, wm_channel_t channel, wm_point_t point,
                      uint32_t value, uint16_t adc_q4, bool present)
{
    wm_settings_t candidate = s->working;
    wm_channel_cal_t *cal = &candidate.channel[channel];
    if (point == WM_POINT_ZERO)
    {
        cal->has_zero = present;
        cal->zero_q4 = adc_q4;
    }
    else
    {
        wm_reference_t *ref = point == WM_POINT_A ? &cal->a : &cal->b;
        *ref = (wm_reference_t){value, adc_q4};
    }
    return preview(s, &candidate);
}

static bool preview(wm_session_t *s, const wm_settings_t *candidate)
{
    if (!wm_curves_prepare(&s->curves, candidate))
    {
        return false;
    }
    s->working = *candidate;
    return true;
}
