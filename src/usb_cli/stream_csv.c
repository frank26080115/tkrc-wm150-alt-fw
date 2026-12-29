/*
 * The slow USB logs send one line of comma-separated values at a time. This file turns either
 * a completed measurement interval or a set of ADC readings into that line, including the
 * timestamp and the required decimal places. The meter can already be collecting the next
 * interval while this text is being assembled. Sending it over USB is handled by stream.c.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "usb_cli/stream_csv.h"

#define UW_US_PER_MWH (WM_UW_US_PER_WH / 1000U)
#define MA_US_PER_UAH (WM_MA_US_PER_MAH / 1000U)

/* Maximum widths at UINT32_MAX ms, UINT32_MAX mV/mA and UINT64_MAX mA.us.
 * Count separators and CRLF as well. USB may split the row across packets. */
_Static_assert(WM_CSV_CAPACITY >= 10 + 6 * 10 + 14 + 14 + 5 + 9 + 2, "Measurement row too long");
_Static_assert(WM_CSV_CAPACITY >= 10 + WM_RANK_COUNT * 5 + 2, "ADC row too long");

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static bool     valid_stats(const wm_raw_stats_t* stats);
static uint8_t* reading(uint8_t* out, uint32_t milli);
static uint8_t* decimal(uint8_t* out, uint64_t value, unsigned places);

// -----------------------------------------------------------------------------
// CSV rows
// -----------------------------------------------------------------------------

size_t wm_csv_measurement(uint8_t out[WM_CSV_CAPACITY], const wm_log_window_t* window)
{
    if (!window || window->raw[WM_VOLTAGE].count != window->raw[WM_CURRENT].count ||
        !valid_stats(&window->raw[WM_VOLTAGE]) || !valid_stats(&window->raw[WM_CURRENT]))
    {
        return 0;
    }

    wm_log_values_t v = wm_log_values(window, WM_VOLTAGE);
    wm_log_values_t a = wm_log_values(window, WM_CURRENT);
    uint8_t*        p = decimal(out, window->millis, 0);
    p                 = reading(p, v.mean);
    p                 = reading(p, a.mean);
    p                 = reading(p, v.minimum);
    p                 = reading(p, v.maximum);
    p                 = reading(p, a.minimum);
    p                 = reading(p, a.maximum);

    /* Round the original integral to 0.001 mAh. Adding half a unit to
     * the numerator could overflow at the end of the counter's range. */
    uint64_t uah = window->charge_ma_us / MA_US_PER_UAH;
    uah += window->charge_ma_us % MA_US_PER_UAH >= MA_US_PER_UAH / 2U;
    *p++ = ',';
    p    = decimal(p, uah, 3);
    *p++ = ',';
    /* Round once to mWh, carrying a rounded fraction of 1000 into whole Wh. */
    uint64_t mwh =
        (uint64_t)window->energy_wh * 1000U + (window->energy_remainder_uw_us + UW_US_PER_MWH / 2U) / UW_US_PER_MWH;
    p    = decimal(p, mwh, 3);
    *p++ = ',';
    p    = decimal(p, window->pwm_us, 0);
    *p++ = '\r';
    *p++ = '\n';
    return (size_t)(p - out);
}

size_t wm_csv_adc(uint8_t out[WM_CSV_CAPACITY], uint32_t now_ms, const wm_snapshot_t* snapshot)
{
    /* A paused ADC leaves the previous numbers in memory. Omit this row so an old
     * measurement never gets a new timestamp. */
    if (!snapshot || !snapshot->fresh)
    {
        return 0;
    }

    uint8_t* p = decimal(out, now_ms, 0);
    for (unsigned i = 0; i < WM_RANK_COUNT; ++i)
    {
        uint16_t code = snapshot->filtered_q16[i] >= (WM_ADC_FULL_SCALE << 16)
                            ? WM_ADC_FULL_SCALE
                            : wm_filtered_adc(snapshot, (wm_rank_t)i);
        *p++          = ',';
        p             = decimal(p, code, 0);
    }
    *p++ = '\r';
    *p++ = '\n';
    return (size_t)(p - out);
}

// -----------------------------------------------------------------------------
// Statistics and fixed-point formatting
// -----------------------------------------------------------------------------

static bool valid_stats(const wm_raw_stats_t* stats)
{
    return stats->count && stats->minimum >= 0 && stats->minimum <= stats->maximum &&
           stats->maximum <= (int16_t)WM_ADC_FULL_SCALE && stats->sum >= (uint64_t)stats->minimum * stats->count &&
           stats->sum <= (uint64_t)stats->maximum * stats->count;
}

static uint8_t* reading(uint8_t* out, uint32_t milli)
{
    *out++ = ',';
    return decimal(out, milli / 10U + (milli % 10U >= 5U), 2);
}

static uint8_t* decimal(uint8_t* out, uint64_t value, unsigned places)
{
    /* Extract digits from right to left. Keep going until there is at least one
     * digit before the decimal point, so a value of 5 with two places prints as
     * 0.05. */
    uint8_t  digits[20];
    unsigned n = 0;
    do
    {
        digits[n++] = '0' + value % 10U;
        value /= 10U;
    } while (value || n <= places);
    while (n)
    {
        if (n == places)
        {
            *out++ = '.';
        }
        *out++ = digits[--n];
    }
    return out;
}
