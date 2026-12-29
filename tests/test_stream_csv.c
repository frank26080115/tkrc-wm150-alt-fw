/* Wire examples computed independently of the meter and CSV encoders. */

#include "usb_cli/stream_csv.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_default_current(void);
static void test_nonlinear_window(void);
static void test_fractional_window(void);
static void test_filtered_adc(void);
static void test_row_limits(void);
static void test_invalid_windows(void);
static void expect_measurement(const wm_log_window_t *window, const char *expected);
static void expect_adc(const wm_snapshot_t *snapshot, uint32_t now_ms, const char *expected);
static void expect_row(const uint8_t *out, size_t length, const char *expected);

int main(void)
{
    test_default_current();
    test_nonlinear_window();
    test_fractional_window();
    test_filtered_adc();
    test_row_limits();
    test_invalid_windows();
    puts("CSV encoding tests passed");
    return 0;
}

// -----------------------------------------------------------------------------
// Measurement windows
// -----------------------------------------------------------------------------

static void test_default_current(void)
{
    wm_log_window_t window = {0};
    assert(wm_curves_prepare(&window.curves, &(wm_settings_t){0}));
    window.raw[WM_VOLTAGE].count = 1;
    window.raw[WM_CURRENT].count = 1;
    expect_measurement(&window, "0,0.00,0.00,0.00,0.00,0.00,0.00,0.000,0.000,0\r\n");
    window.raw[WM_CURRENT] = (wm_raw_stats_t){819, 819, 819, 1};
    expect_measurement(&window, "0,0.00,32.00,0.00,0.00,32.00,32.00,0.000,0.000,0\r\n");
    window.raw[WM_CURRENT] = (wm_raw_stats_t){4095, 4095, 4095, 1};
    expect_measurement(&window, "0,0.00,160.00,0.00,0.00,160.00,160.00,0.000,0.000,0\r\n");
}

static void test_nonlinear_window(void)
{
    wm_settings_t settings = {0};
    settings.channel[WM_VOLTAGE].a = (wm_reference_t){10000, 1000 * 16};
    settings.channel[WM_CURRENT] = (wm_channel_cal_t){
        .has_zero = true, .zero_q4 = 100 * 16,
        .a = {5000, 1100 * 16}, .b = {10000, 1600 * 16}
    };
    wm_curves_t curves;
    wm_model_t model;
    wm_log_window_t window;
    assert(wm_curves_prepare(&curves, &settings));
    wm_model_init(&model, &curves, 12200);
    wm_log_start(&model);
    const uint16_t scans[][WM_RANK_COUNT] = {
        {123, 2400, 600, 71, 900},
        {456, 2415, 1600, 98, 880}
    };
    for (unsigned i = 0; i < 1020; ++i)
    {
        assert(wm_model_scan(&model, scans[i % 2], 12200 + (i + 1) * 105U / 1000U));
    }
    assert(wm_log_close(&model, 12307, 1501, &window));
    /* Mean code 1100 is 5 A. Charge instead integrates the two endpoints
     * at 2.5 and 10 A for 510 scans each, or 0.1859375 mAh in all. */
    expect_measurement(&window, "12307,24.08,5.00,24.00,24.15,2.50,10.00,0.186,0.004,1501\r\n");
    assert(wm_model_scan(&model, scans[0], 12308));
    assert(wm_log_close(&model, 12308, 0, &window));
    expect_measurement(&window, "12308,24.00,2.50,24.00,24.00,2.50,2.50,0.186,0.004,0\r\n");
}

static void test_fractional_window(void)
{
    wm_settings_t settings = {0};
    settings.channel[WM_VOLTAGE].a = (wm_reference_t){2000, 100 * 16};
    settings.channel[WM_CURRENT].a = (wm_reference_t){5000, 100 * 16};
    wm_log_window_t window = {.millis = 7};
    assert(wm_curves_prepare(&window.curves, &settings));
    /* 49.5 * 20 mV = 990 mV and 99.5 * 50 mA = 4975 mA. */
    window.raw[WM_VOLTAGE] = (wm_raw_stats_t){49, 50, 99, 2};
    window.raw[WM_CURRENT] = (wm_raw_stats_t){99, 100, 199, 2};
    window.energy_wh = 12;
    window.energy_remainder_uw_us = WM_UW_US_PER_WH - WM_UW_US_PER_WH / 2000U - 1;
    window.charge_ma_us = 3598199999U;
    expect_measurement(&window, "7,0.99,4.98,0.98,1.00,4.95,5.00,0.999,12.999,0\r\n");
    ++window.charge_ma_us;
    ++window.energy_remainder_uw_us;
    expect_measurement(&window, "7,0.99,4.98,0.98,1.00,4.95,5.00,1.000,13.000,0\r\n");
}

// -----------------------------------------------------------------------------
// Diagnostic snapshots and boundaries
// -----------------------------------------------------------------------------

static void test_filtered_adc(void)
{
    wm_snapshot_t snapshot = {
        .sample_ms = 12299, .raw_knob = 3890, .fresh = true,
        .filtered_q16 = {
            [WM_RANK_AUX] = (3400U << 16) + 32767U,
            [WM_RANK_VOLTAGE] = (1860U << 16) + 32768U,
            [WM_RANK_CURRENT] = 1102U << 16,
            [WM_RANK_UNKNOWN] = 16U << 16,
            [WM_RANK_KNOB] = (1999U << 16) + 65535U
        }
    };
    expect_adc(&snapshot, 12300, "12300,3400,1861,1102,16,2000\r\n");
    snapshot.filtered_q16[WM_RANK_AUX] = 0;
    snapshot.filtered_q16[WM_RANK_VOLTAGE] = 4096U << 16;
    snapshot.filtered_q16[WM_RANK_CURRENT] = UINT32_MAX;
    expect_adc(&snapshot, 0, "0,0,4095,4095,16,2000\r\n");
    snapshot.fresh = false;
    expect_adc(&snapshot, 1, "");
}

static void test_row_limits(void)
{
    wm_snapshot_t snapshot = {.fresh = true};
    for (unsigned i = 0; i < WM_RANK_COUNT; ++i)
    {
        snapshot.filtered_q16[i] = 4095U << 16;
    }
    expect_adc(&snapshot, UINT32_MAX, "4294967295,4095,4095,4095,4095,4095\r\n");

    wm_settings_t settings = {0};
    settings.channel[WM_VOLTAGE].a = (wm_reference_t){1000, WM_ADC_Q4_MAX};
    settings.channel[WM_CURRENT].a = (wm_reference_t){UINT32_MAX, WM_ADC_Q4_MAX};
    wm_log_window_t window = {.millis = UINT32_MAX, .charge_ma_us = UINT64_MAX,
                              .energy_wh = UINT32_MAX, .energy_remainder_uw_us = WM_UW_US_PER_WH - 1};
    assert(wm_curves_prepare(&window.curves, &settings));
    window.raw[WM_CURRENT] = window.raw[WM_VOLTAGE] = (wm_raw_stats_t){4095, 4095, 4095, 1};
    expect_measurement(&window, "4294967295,1.00,4294967.30,1.00,1.00,"
                                "4294967.30,4294967.30,5124095576.030,4294967296.000,0\r\n");

    /* Exercise the conservative 93-byte bound even though settings would
     * reject the two maximum slopes together due to the power limit. */
    window.curves.channel[WM_VOLTAGE] = window.curves.channel[WM_CURRENT];
    expect_measurement(&window, "4294967295,4294967.30,4294967.30,4294967.30,"
                                "4294967.30,4294967.30,4294967.30,5124095576.030,4294967296.000,0\r\n");
}

static void test_invalid_windows(void)
{
    wm_log_window_t window = {0};
    assert(wm_curves_prepare(&window.curves, &(wm_settings_t){0}));
    expect_measurement(&window, "");
    window.raw[WM_CURRENT].count = 1;
    expect_measurement(&window, "");
    window.raw[WM_VOLTAGE].count = 2;
    expect_measurement(&window, "");
    window.raw[WM_VOLTAGE] = (wm_raw_stats_t){-1, -1, 0, 1};
    expect_measurement(&window, "");
    window.raw[WM_VOLTAGE] = (wm_raw_stats_t){10, 10, UINT32_MAX, 1};
    expect_measurement(&window, "");
}

// -----------------------------------------------------------------------------
// Byte checks
// -----------------------------------------------------------------------------

static void expect_measurement(const wm_log_window_t *window, const char *expected)
{
    uint8_t out[WM_CSV_CAPACITY];
    memset(out, 0xa5, sizeof(out));
    size_t length = wm_csv_measurement(out, window);
    expect_row(out, length, expected);
}

static void expect_adc(const wm_snapshot_t *snapshot, uint32_t now_ms, const char *expected)
{
    uint8_t out[WM_CSV_CAPACITY];
    memset(out, 0xa5, sizeof(out));
    size_t length = wm_csv_adc(out, now_ms, snapshot);
    expect_row(out, length, expected);
}

static void expect_row(const uint8_t *out, size_t length, const char *expected)
{
    assert(length == strlen(expected));
    assert(length <= WM_CSV_CAPACITY);
    assert(memcmp(out, expected, length) == 0);
    for (size_t i = length; i < WM_CSV_CAPACITY; ++i)
    {
        assert(out[i] == 0xa5);
    }
}
