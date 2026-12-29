/* Complete normal scans drive the meter. Foreground readers use snapshots,
 * independent of the rates at which the display and USB can consume them. */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "meter_model.h"

#include <string.h>

/* round((1 - exp(-105 us / tau)) * 2^24), with tau of 20, 10 and 62.5 ms. */
_Static_assert(WM_FULL_SCAN_US == 105, "Recompute the filter coefficients");
#define FILTER_ONE (1U << 24)
static const uint32_t alpha[WM_RANK_COUNT] = {[WM_RANK_AUX]     = 87850,
                                              [WM_RANK_VOLTAGE] = 175239,
                                              [WM_RANK_CURRENT] = 175239,
                                              [WM_RANK_UNKNOWN] = 87850,
                                              [WM_RANK_KNOB]    = 28162};

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static void filter_scan(wm_model_t* m, const uint16_t* scan);
static void integrate(wm_snapshot_t* s, const uint16_t* scan);
static void update_history(wm_model_t* m, uint32_t now_ms, bool valid);
static void mark_gaps(wm_model_t* m, uint32_t count);
static void reset_window(wm_model_t* m);
static bool add_sample(wm_raw_stats_t* stats, uint16_t code);

// -----------------------------------------------------------------------------
// Measurement and publication
// -----------------------------------------------------------------------------

void wm_model_init(wm_model_t* m, const wm_curves_t* curves, uint32_t start_ms)
{
    memset(m, 0, sizeof(*m));
    m->history_ms    = start_ms;
    m->latest.curves = *curves;
}

bool wm_model_scan(wm_model_t* m, const uint16_t scan[WM_RANK_COUNT], uint32_t now_ms)
{
    for (unsigned i = 0; i < WM_RANK_COUNT; ++i)
    {
        if (scan[i] > WM_ADC_FULL_SCALE)
        {
            wm_model_gap(m, now_ms);
            return false;
        }
    }

    wm_snapshot_t* s = &m->latest;
    filter_scan(m, scan);
    m->filters_seeded = true;
    integrate(s, scan);
    if (m->logging && !m->invalid_window)
    {
        if (!add_sample(&m->raw[WM_CURRENT], scan[WM_RANK_CURRENT]) ||
            !add_sample(&m->raw[WM_VOLTAGE], scan[WM_RANK_VOLTAGE]))
        {
            m->invalid_window = true;
        }
    }
    update_history(m, now_ms, true);
    s->raw_knob  = scan[WM_RANK_KNOB];
    s->sample_ms = now_ms;
    s->fresh     = true;
    ++s->sequence;
    return true;
}

void wm_model_gap(wm_model_t* m, uint32_t now_ms)
{
    m->latest.fresh   = false;
    m->invalid_window = m->logging;
    update_history(m, now_ms, false);
}

void wm_model_apply(wm_model_t* m, const wm_curves_t* curves)
{
    /* Keep both totals and filtered codes. Never convert a single logging
     * window with coefficients from two different revisions. */
    if (m->logging && m->raw[WM_CURRENT].count)
    {
        m->invalid_window = true;
    }
    m->latest.curves = *curves;
    ++m->latest.revision;
}

void wm_model_snapshot(const wm_model_t* m, wm_snapshot_t* snapshot)
{
    *snapshot = m->latest;
}

// -----------------------------------------------------------------------------
// Logging windows
// -----------------------------------------------------------------------------

void wm_log_start(wm_model_t* m)
{
    reset_window(m);
    m->logging = true;
}

void wm_log_stop(wm_model_t* m)
{
    m->logging = false;
    reset_window(m);
}

bool wm_log_close(wm_model_t* m, uint32_t now_ms, uint16_t pwm_us, wm_log_window_t* window)
{
    if (!m->logging)
    {
        return false;
    }
    bool valid =
        !m->invalid_window && !m->latest.charge_overflow && m->raw[WM_CURRENT].count && m->raw[WM_VOLTAGE].count;
    if (valid)
    {
        window->millis                 = now_ms;
        window->pwm_us                 = pwm_us;
        window->charge_ma_us           = m->latest.charge_ma_us;
        window->energy_wh              = m->latest.energy_wh;
        window->energy_remainder_uw_us = m->latest.energy_remainder_uw_us;
        window->revision               = m->latest.revision;
        window->curves                 = m->latest.curves;
        memcpy(window->raw, m->raw, sizeof(window->raw));
    }
    reset_window(m);
    return valid;
}

wm_log_values_t wm_log_values(const wm_log_window_t* window, wm_channel_t channel)
{
    const wm_raw_stats_t* stats = &window->raw[channel];
    const wm_curve_t*     curve = &window->curves.channel[channel];
    return (wm_log_values_t){.mean    = wm_convert_mean(curve, stats->sum, stats->count),
                             .minimum = wm_convert_q4(curve, (uint16_t)stats->minimum * 16U),
                             .maximum = wm_convert_q4(curve, (uint16_t)stats->maximum * 16U)};
}

// -----------------------------------------------------------------------------
// Snapshot and history readers
// -----------------------------------------------------------------------------

wm_live_values_t wm_live_values(const wm_snapshot_t* s)
{
    uint32_t mv = wm_convert_q4(&s->curves.channel[WM_VOLTAGE], wm_filtered_q4(s, WM_RANK_VOLTAGE));
    uint32_t ma = wm_convert_q4(&s->curves.channel[WM_CURRENT], wm_filtered_q4(s, WM_RANK_CURRENT));
    return (wm_live_values_t){mv, ma, wm_power_mw(mv, ma)};
}

uint16_t wm_filtered_adc(const wm_snapshot_t* s, wm_rank_t rank)
{
    return (s->filtered_q16[rank] + 32768U) >> 16;
}

uint16_t wm_filtered_q4(const wm_snapshot_t* s, wm_rank_t rank)
{
    return (s->filtered_q16[rank] + 2048U) >> 12;
}

bool wm_history_read(const wm_model_t*          m,
                     const wm_history_cursor_t* cursor,
                     unsigned                   age,
                     uint16_t                   pair_q4[WM_CHANNEL_COUNT])
{
    if (age >= cursor->count)
    {
        return false;
    }
    unsigned slot       = (cursor->next + WM_HISTORY_SLOTS - 1U - age) % WM_HISTORY_SLOTS;
    pair_q4[WM_CURRENT] = m->history_q4[WM_CURRENT][slot];
    pair_q4[WM_VOLTAGE] = m->history_q4[WM_VOLTAGE][slot];
    return pair_q4[WM_CURRENT] != WM_HISTORY_GAP && pair_q4[WM_VOLTAGE] != WM_HISTORY_GAP;
}

bool wm_history_intact(const wm_snapshot_t* start, const wm_snapshot_t* end, unsigned width)
{
    unsigned used = width < start->history.count ? width : start->history.count;
    return start->revision == end->revision && end->history.writes - start->history.writes <= WM_HISTORY_SLOTS - used;
}

// -----------------------------------------------------------------------------
// Per-scan operations
// -----------------------------------------------------------------------------

static void filter_scan(wm_model_t* m, const uint16_t* scan)
{
    for (unsigned i = 0; i < WM_RANK_COUNT; ++i)
    {
        uint32_t  target = (uint32_t)scan[i] << 16;
        uint32_t* state  = &m->latest.filtered_q16[i];
        if (!m->filters_seeded)
        {
            *state        = target;
            m->residue[i] = 0;
            continue;
        }
        /* Unsigned weighted sum avoids shifting negative corrections. Carry
         * discarded low bits so even a one-code step can settle completely. */
        uint64_t sum  = (uint64_t)*state * (FILTER_ONE - alpha[i]) + (uint64_t)target * alpha[i] + m->residue[i];
        *state        = (uint32_t)(sum >> 24);
        m->residue[i] = (uint32_t)sum & (FILTER_ONE - 1U);
    }
}

static void integrate(wm_snapshot_t* s, const uint16_t* scan)
{
    /* Raw calibrated current includes noise above a clamped zero. Measure
     * the resulting no-load drift before choosing any compensation. */
    uint32_t ma        = wm_convert_q4(&s->curves.channel[WM_CURRENT], scan[WM_RANK_CURRENT] * 16U);
    uint32_t mv        = wm_convert_q4(&s->curves.channel[WM_VOLTAGE], scan[WM_RANK_VOLTAGE] * 16U);
    uint64_t increment = (uint64_t)ma * WM_FULL_SCAN_US;
    if (UINT64_MAX - s->charge_ma_us < increment)
    {
        s->charge_ma_us    = UINT64_MAX;
        s->charge_overflow = true;
    }
    else
    {
        s->charge_ma_us += increment;
    }

    /* Multiply the paired readings before averaging. Curve validation limits
     * power to UINT32_MAX mW, so even a maximum scan adds less than one Wh.
     * Carry whole Wh without division or loss of sub-mW power in the ISR. */
    s->energy_remainder_uw_us += increment * mv;
    if (s->energy_remainder_uw_us >= WM_UW_US_PER_WH)
    {
        if (s->energy_wh == UINT32_MAX)
        {
            s->energy_remainder_uw_us = WM_UW_US_PER_WH - 1U;
        }
        else
        {
            ++s->energy_wh;
            s->energy_remainder_uw_us -= WM_UW_US_PER_WH;
        }
    }
}

// -----------------------------------------------------------------------------
// Wall-clock history
// -----------------------------------------------------------------------------

static void update_history(wm_model_t* m, uint32_t now_ms, bool valid)
{
    uint32_t elapsed = now_ms - m->history_ms;
    if (elapsed < WM_HISTORY_PERIOD_MS)
    {
        return;
    }
    uint32_t due = elapsed / WM_HISTORY_PERIOD_MS;
    m->history_ms += due * WM_HISTORY_PERIOD_MS;
    if (!valid || due > 1)
    {
        mark_gaps(m, due - (valid ? 1U : 0U));
        if (!valid)
        {
            return;
        }
    }

    wm_history_cursor_t* cursor                  = &m->latest.history;
    uint16_t             codes[WM_CHANNEL_COUNT] = {[WM_CURRENT] = wm_filtered_q4(&m->latest, WM_RANK_CURRENT),
                                                    [WM_VOLTAGE] = wm_filtered_q4(&m->latest, WM_RANK_VOLTAGE)};
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        m->history_q4[i][cursor->next] = codes[i];
        uint32_t value                 = wm_convert_q4(&m->latest.curves.channel[i], codes[i]);
        if (value > cursor->peak[i])
        {
            cursor->peak[i] = value;
        }
    }
    cursor->next = (cursor->next + 1U) % WM_HISTORY_SLOTS;
    if (cursor->count < WM_HISTORY_SLOTS)
    {
        ++cursor->count;
    }
    ++cursor->writes;
}

static void mark_gaps(wm_model_t* m, uint32_t count)
{
    wm_history_cursor_t* cursor = &m->latest.history;
    if (count >= WM_HISTORY_SLOTS)
    {
        memset(m->history_q4, 0xff, sizeof(m->history_q4));
    }
    else
    {
        for (unsigned i = 0; i < count; ++i)
        {
            unsigned slot                   = (cursor->next + i) % WM_HISTORY_SLOTS;
            m->history_q4[WM_CURRENT][slot] = WM_HISTORY_GAP;
            m->history_q4[WM_VOLTAGE][slot] = WM_HISTORY_GAP;
        }
    }
    cursor->next  = (cursor->next + count) % WM_HISTORY_SLOTS;
    unsigned used = cursor->count + count;
    cursor->count = used < WM_HISTORY_SLOTS ? used : WM_HISTORY_SLOTS;
    cursor->writes += count;
}

// -----------------------------------------------------------------------------
// Raw statistics
// -----------------------------------------------------------------------------

static void reset_window(wm_model_t* m)
{
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        m->raw[i] = (wm_raw_stats_t){.minimum = -1, .maximum = -1};
    }
    m->invalid_window = false;
}

static bool add_sample(wm_raw_stats_t* stats, uint16_t code)
{
    if (stats->count == UINT32_MAX || stats->sum > UINT32_MAX - code)
    {
        return false;
    }
    if (stats->minimum < 0 || code < stats->minimum)
    {
        stats->minimum = code;
    }
    if (code > stats->maximum)
    {
        stats->maximum = code;
    }
    stats->sum += code;
    ++stats->count;
    return true;
}
