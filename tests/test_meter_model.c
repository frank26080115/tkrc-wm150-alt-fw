/* Drive the production full-scan model with a synthetic ADC and clock. */

#include "meter_model.h"

#include <assert.h>
#include <stdio.h>

static const wm_settings_t defaults = {.font_policy = WM_FONT_SMALL};
static const wm_settings_t measured = {
    .channel[WM_CURRENT] = {
        .zero_q4 = 100 * 16, .has_zero = true,
        .a = {5000, 1100 * 16}, .b = {10000, 1600 * 16}
    },
    .channel[WM_VOLTAGE].a = {24000, 2000 * 16}
};

static void test_filter_response(void);
static void test_charge_and_cadence(void);
static void test_energy(void);
static void test_log_boundary(void);
static void test_history(void);
static void test_slow_reader(void);
static void test_faults_and_limits(void);
static void test_zero_drift(void);
static void initialize(wm_model_t *model, const wm_settings_t *settings, uint32_t tick);

// -----------------------------------------------------------------------------
// Scan processing
// -----------------------------------------------------------------------------

int main(void)
{
    test_filter_response();
    test_charge_and_cadence();
    test_energy();
    test_log_boundary();
    test_history();
    test_slow_reader();
    test_faults_and_limits();
    test_zero_drift();
    puts("WM150 full-scan meter, history and logging tests passed");
    return 0;
}

static void test_filter_response(void)
{
    const unsigned tau_us[] = {20000, 10000, 10000, 20000, 62500};
    for (unsigned rank = 0; rank < WM_RANK_COUNT; ++rank)
    {
        wm_model_t m;
        initialize(&m, &defaults, 0);
        uint16_t scan[] = {1, 2, 3, 4, 5};
        assert(wm_model_scan(&m, scan, 0));
        assert(m.latest.fresh && m.latest.raw_knob == 5);
        for (unsigned i = 0; i < WM_RANK_COUNT; ++i)
        {
            assert(wm_filtered_adc(&m.latest, i) == i + 1);
        }

        scan[rank] += 4000;
        const unsigned steps = (3U * tau_us[rank] + WM_FULL_SCAN_US / 2U) / WM_FULL_SCAN_US;
        for (unsigned n = 1; n <= steps; ++n)
        {
            assert(wm_model_scan(&m, scan, n * 105 / 1000));
        }
        unsigned delta = wm_filtered_adc(&m.latest, rank) - (rank + 1);
        assert(delta >= 3798 && delta <= 3804); /* 1 - exp(-3) */
        for (unsigned i = 0; i < WM_RANK_COUNT; ++i)
        {
            assert(i == rank || wm_filtered_adc(&m.latest, i) == i + 1);
        }

        /* A one-scan impulse must decay on the same channel. */
        initialize(&m, &defaults, 0);
        scan[rank] = 1000;
        assert(wm_model_scan(&m, scan, 0));
        scan[rank] = 4095;
        assert(wm_model_scan(&m, scan, 0));
        uint32_t peak = m.latest.filtered_q16[rank];
        assert(peak > 1000U * 65536);
        scan[rank] = 1000;
        assert(wm_model_scan(&m, scan, 0));
        assert(m.latest.filtered_q16[rank] < peak);
        scan[rank] = 999;
        for (unsigned n = 1; n <= 40000; ++n)
        {
            assert(wm_model_scan(&m, scan, n * 105 / 1000));
        }
        assert(wm_filtered_q4(&m.latest, rank) == 999 * 16);
    }
}

static void test_charge_and_cadence(void)
{
    const uint16_t scan[] = {3400, 2000, 1800, 16, 2000}; /* 24 V, 12 A */
    const uint32_t start = UINT32_MAX - 200;
    const unsigned periods[] = {25, 50, 100, 0};
    for (unsigned i = 0; i < 4; ++i)
    {
        wm_model_t m;
        initialize(&m, &measured, start);
        wm_log_start(&m);
        unsigned rows = 0, seen = 0;
        uint32_t last = start;
        for (unsigned n = 1; n <= 100000; ++n)
        {
            unsigned elapsed = n * 105 / 1000;
            uint32_t now = start + elapsed;
            assert(wm_model_scan(&m, scan, now));
            assert(m.latest.history.writes == elapsed / 25);
            if (periods[i] && now - last >= periods[i])
            {
                wm_log_window_t w;
                assert(wm_log_close(&m, now, 0, &w));
                assert(w.millis == now && w.raw[WM_CURRENT].count == n - seen);
                assert(w.raw[WM_VOLTAGE].count == n - seen);
                assert(w.charge_ma_us == UINT64_C(12000) * n * 105);
                seen = n;
                last = now;
                ++rows;
                if (elapsed == 10000)
                {
                    assert(rows == 10000 / periods[i] && m.latest.history.writes == 400);
                }
            }
        }
        assert(m.latest.sequence == 100000 && m.latest.sample_ms - start == 10500);
        assert(m.latest.charge_ma_us == 35 * WM_MA_US_PER_MAH);
        assert(m.latest.energy_wh == 0);
        assert(m.latest.energy_remainder_uw_us == 84 * (WM_UW_US_PER_WH / 100));
        assert(m.latest.history.writes == 420 && m.latest.history.count == 328);
        assert(m.latest.history.next == 92 && m.latest.history.peak[WM_CURRENT] == 12000);
        assert(m.latest.history.peak[WM_VOLTAGE] == 24000);
        assert(wm_live_values(&m.latest).power_mw == 288000);
        assert(periods[i] ? rows == 10500 / periods[i] : m.raw[WM_CURRENT].count == 100000);
    }
}

static void test_energy(void)
{
    wm_model_t m;
    initialize(&m, &measured, 0);
    /* Neither scan delivers power, though both filtered channels become
     * positive. A gap must not contribute any estimated energy either. */
    uint16_t scan[] = {0, 2000, 100, 0, 0};
    assert(wm_model_scan(&m, scan, 0));
    scan[WM_RANK_VOLTAGE] = 0;
    scan[WM_RANK_CURRENT] = 1800;
    assert(wm_model_scan(&m, scan, 1));
    wm_model_gap(&m, 2000);
    assert(!m.latest.energy_wh && !m.latest.energy_remainder_uw_us);

    /* Cross a whole Wh at 48 V and 120 A. The product exceeds 32 bits. */
    wm_settings_t high = measured;
    high.channel[WM_CURRENT].b.value = 120000;
    initialize(&m, &high, 2000);
    scan[WM_RANK_VOLTAGE] = 4000;
    scan[WM_RANK_CURRENT] = 1600;
    m.latest.energy_remainder_uw_us = WM_UW_US_PER_WH - 1;
    assert(wm_model_scan(&m, scan, 2001));
    uint64_t remaining = UINT64_C(48000) * 120000 * 105 - 1;
    assert(m.latest.energy_wh == 1 && m.latest.energy_remainder_uw_us == remaining);

    /* Preserve the previous total and include even a 60 uW sample. */
    wm_curves_t curves;
    assert(wm_curves_prepare(&curves, &measured));
    wm_model_apply(&m, &curves);
    scan[WM_RANK_VOLTAGE] = 1;
    scan[WM_RANK_CURRENT] = 101;
    assert(wm_model_scan(&m, scan, 2002));
    assert(m.latest.energy_wh == 1 && m.latest.energy_remainder_uw_us == remaining + 60 * 105);

    m.latest.energy_wh = UINT32_MAX;
    m.latest.energy_remainder_uw_us = WM_UW_US_PER_WH - 1;
    assert(wm_model_scan(&m, scan, 2003));
    assert(m.latest.energy_wh == UINT32_MAX && m.latest.energy_remainder_uw_us == WM_UW_US_PER_WH - 1);
}

// -----------------------------------------------------------------------------
// Window and history boundaries
// -----------------------------------------------------------------------------

static void test_log_boundary(void)
{
    wm_model_t m;
    initialize(&m, &measured, 12200);
    uint16_t scan[] = {0, 1000, 600, 0, 0};
    wm_log_window_t w;
    assert(wm_model_scan(&m, scan, 12200)); /* before start */
    wm_log_start(&m);
    for (unsigned i = 0; i < 1020; ++i)
    {
        scan[WM_RANK_CURRENT] = i % 2 ? 1600 : 600;
        scan[WM_RANK_VOLTAGE] = i % 2 ? 3000 : 1000;
        assert(wm_model_scan(&m, scan, 12200 + (i + 1) * 105 / 1000));
    }
    assert(wm_log_close(&m, 12307, 0, &w));
    assert(w.millis == 12307 && w.revision == 0 && w.raw[WM_CURRENT].count == 1020);
    assert(w.charge_ma_us == (2500 + 510 * (2500 + 10000)) * 105U);
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        assert(m.raw[i].minimum == -1 && m.raw[i].maximum == -1);
        assert(!m.raw[i].count && !m.raw[i].sum);
    }

    /* A subsequent sample in the same tick belongs to the new window. */
    assert(wm_model_scan(&m, scan, 12307));
    assert(m.raw[WM_CURRENT].count == 1 && m.raw[WM_CURRENT].sum == 1600);
    wm_curves_t preview;
    assert(wm_curves_prepare(&preview, &defaults));
    wm_model_apply(&m, &preview);
    assert(m.latest.revision == 1 && m.latest.charge_ma_us == w.charge_ma_us + 10000 * 105);
    wm_log_values_t current = wm_log_values(&w, WM_CURRENT);
    wm_log_values_t volts = wm_log_values(&w, WM_VOLTAGE);
    assert(current.mean == 5000 && current.minimum == 2500 && current.maximum == 10000);
    assert(volts.mean == 24000 && volts.minimum == 12000 && volts.maximum == 36000);
    assert(!wm_log_close(&m, 12407, 0, &w));
    wm_log_start(&m);
    assert(wm_model_scan(&m, scan, 12408));
    wm_log_stop(&m);
    assert(!wm_log_close(&m, 12408, 0, &w) && m.raw[WM_CURRENT].count == 0);
}

static void test_history(void)
{
    wm_model_t m;
    initialize(&m, &measured, 0);
    uint16_t scan[] = {0, 2000, 1800, 0, 0};
    uint16_t pair[2];
    wm_snapshot_t start;
    assert(!wm_history_read(&m, &m.latest.history, 0, pair));
    for (unsigned n = 1; n <= 400; ++n)
    {
        scan[WM_RANK_VOLTAGE] = n;
        scan[WM_RANK_CURRENT] = 4095 - n;
        assert(wm_model_scan(&m, scan, 25 * n));
        assert(wm_history_read(&m, &m.latest.history, 0, pair));
        assert(pair[WM_CURRENT] == wm_filtered_q4(&m.latest, WM_RANK_CURRENT));
        assert(pair[WM_VOLTAGE] == wm_filtered_q4(&m.latest, WM_RANK_VOLTAGE));
        if (n == 334)
        {
            wm_model_snapshot(&m, &start);
        }
        if (n == 399)
        {
            assert(wm_history_intact(&start, &m.latest, 263));
        }
    }
    assert(!wm_history_intact(&start, &m.latest, 263));
    assert(wm_history_intact(&start, &m.latest, 119));
    assert(!wm_history_read(&m, &m.latest.history, 328, pair));
    for (unsigned age = 0; age < 328; ++age)
    {
        assert(wm_history_read(&m, &m.latest.history, age, pair));
        assert(pair[WM_CURRENT] + pair[WM_VOLTAGE] == 4095 * 16);
    }
    assert(m.latest.history.peak[WM_CURRENT] == 34940);
    wm_model_snapshot(&m, &start);
    wm_model_gap(&m, 10075);
    assert(!m.latest.fresh && m.latest.history.writes == 403);
    assert(wm_model_scan(&m, scan, 10100));
    assert(m.latest.charge_ma_us == start.charge_ma_us + (uint64_t)30950 * 105);
    for (unsigned age = 0; age <= 4; ++age)
    {
        assert(wm_history_read(&m, &m.latest.history, age, pair) == (age == 0 || age == 4));
    }
    wm_model_gap(&m, 30100);
    assert(m.latest.history.writes == 1204 && m.latest.history.next == 1204 % 328);
    for (unsigned age = 0; age < 328; ++age)
    {
        assert(!wm_history_read(&m, &m.latest.history, age, pair));
    }
}

static void test_slow_reader(void)
{
    /* No display or log service for 135 ms. The historical impulse and
     * its peak must survive the delay even after the filter settles. */
    wm_model_t m;
    initialize(&m, &measured, 0);
    uint16_t scan[] = {0, 2000, 1800, 0, 0};
    wm_snapshot_t before, after;
    wm_model_snapshot(&m, &before);
    for (unsigned n = 1; n <= 1286; ++n)
    {
        unsigned tick = n * 105 / 1000;
        scan[WM_RANK_CURRENT] = tick <= 25 ? 1800 : 100;
        assert(wm_model_scan(&m, scan, tick));
    }
    wm_model_snapshot(&m, &after);
    assert(after.sample_ms == 135 && after.history.writes - before.history.writes == 5);
    assert(after.history.peak[WM_CURRENT] == 12000);
    assert(wm_live_values(&after).current_ma < 1);
    uint16_t pair[2];
    assert(wm_history_read(&m, &after.history, 4, pair));
    assert(pair[WM_CURRENT] == 1800 * 16 && pair[WM_VOLTAGE] == 2000 * 16);
    wm_curves_t changed;
    assert(wm_curves_prepare(&changed, &defaults));
    wm_model_apply(&m, &changed);
    assert(!wm_history_intact(&after, &m.latest, 263));
    assert(wm_history_read(&m, &m.latest.history, 4, pair));
    assert(wm_convert_q4(&after.curves.channel[WM_CURRENT], pair[WM_CURRENT]) == 12000);
    assert(wm_convert_q4(&m.latest.curves.channel[WM_CURRENT], pair[WM_CURRENT]) == 70330);
}

static void test_faults_and_limits(void)
{
    wm_model_t m;
    initialize(&m, &defaults, 0);
    uint16_t scan[] = {4095, 4095, 4095, 4095, 4095};
    wm_log_window_t w;
    wm_log_start(&m);
    assert(!wm_log_close(&m, 0, 0, &w));
    assert(wm_model_scan(&m, scan, 1));
    assert(wm_live_values(&m.latest).current_ma == 160000);
    assert(wm_live_values(&m.latest).voltage_mv == 52987);
    m.raw[WM_CURRENT].sum = UINT32_MAX - 4095;
    assert(wm_model_scan(&m, scan, 2) && !m.invalid_window);
    assert(wm_model_scan(&m, scan, 3) && m.invalid_window);
    assert(!wm_log_close(&m, 3, 0, &w));
    m.raw[WM_VOLTAGE].count = UINT32_MAX;
    assert(wm_model_scan(&m, scan, 4));
    assert(!wm_log_close(&m, 4, 0, &w));
    assert(wm_model_scan(&m, scan, 5) && wm_log_close(&m, 5, 0, &w));
    assert(w.raw[WM_CURRENT].count == 1 && w.charge_ma_us == 5U * 160000 * 105);

    scan[WM_RANK_AUX] = 4096;
    assert(!wm_model_scan(&m, scan, 6));
    assert(m.latest.sequence == 5 && !m.latest.fresh && m.latest.charge_ma_us == w.charge_ma_us);
    assert(!wm_log_close(&m, 6, 0, &w));
    m.latest.charge_ma_us = UINT64_MAX - 1;
    scan[WM_RANK_AUX] = 0;
    assert(wm_model_scan(&m, scan, 7));
    assert(m.latest.charge_overflow && m.latest.charge_ma_us == UINT64_MAX);
    assert(!wm_log_close(&m, 7, 0, &w));
}

static void test_zero_drift(void)
{
    wm_model_t m;
    initialize(&m, &measured, 0);
    uint16_t scan[] = {0, 0, 100, 0, 0};
    assert(wm_model_scan(&m, scan, 0) && m.latest.charge_ma_us == 0);
    /* Deliberate +/-1 code noise. Integrating clamped raw values gives
     * a 2.5 mA bias in this fixture. Do not invent a board noise floor. */
    for (unsigned i = 0; i < 1000; ++i)
    {
        scan[WM_RANK_CURRENT] = i % 2 ? 99 : 101;
        assert(wm_model_scan(&m, scan, i * 105 / 1000));
    }
    assert(m.latest.charge_ma_us == 500 * 5 * 105);
}

static void initialize(wm_model_t *model, const wm_settings_t *settings, uint32_t tick)
{
    wm_curves_t curves;
    assert(wm_curves_prepare(&curves, settings));
    wm_model_init(model, &curves, tick);
    assert(!model->latest.fresh && !model->latest.charge_ma_us);
    assert(!model->latest.energy_wh && !model->latest.energy_remainder_uw_us);
}
