/* Compare production calibration math with exact rational results on the host. */

#include "meter_curve.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Test fixture and prototypes
// -----------------------------------------------------------------------------

static const wm_channel_cal_t two_points = {
    .has_zero = true, .zero_q4 = 100 * 16,
    .a = {.value = 5000, .adc_q4 = 1100 * 16},
    .b = {.value = 10000, .adc_q4 = 1600 * 16}
};

static void test_defaults_and_zero(void);
static void test_partial_and_two_point(void);
static void test_fractional_means(void);
static void test_invalid_settings(void);
static void test_arithmetic_limits(void);
static void check_segment(const wm_curve_t *curve, unsigned x0, unsigned y0,
                          unsigned span, unsigned rise, unsigned end);

// -----------------------------------------------------------------------------
// Conversion tests
// -----------------------------------------------------------------------------

int main(void)
{
    test_defaults_and_zero();
    test_partial_and_two_point();
    test_fractional_means();
    test_invalid_settings();
    test_arithmetic_limits();
    puts("WM150 calibration curves and power tests passed");
    return 0;
}

static void test_defaults_and_zero(void)
{
    wm_settings_t settings = {.font_policy = WM_FONT_SMALL};
    wm_curves_t curves;
    const wm_curve_t *current = &curves.channel[WM_CURRENT];
    const wm_curve_t *voltage = &curves.channel[WM_VOLTAGE];
    assert(wm_curves_prepare(&curves, &settings));
    assert(wm_convert_q4(current, 0) == 0);
    assert(wm_convert_q4(current, 819 * 16) == 32000);
    assert(wm_convert_q4(current, 2048 * 16) == 80020);
    assert(wm_convert_q4(current, 4095 * 16) == 160000);
    assert(wm_convert_q4(voltage, 4095 * 16) == 52987);
    assert(wm_convert_q4(voltage, UINT16_MAX) == 0);
    check_segment(current, 0, 0, 65520, 160000, 65520);
    check_segment(voltage, 0, 0, 1536 * 16, 19875, 65520);

    settings.channel[WM_CURRENT].has_zero = true;  /* measured zero code */
    settings.channel[WM_VOLTAGE].has_zero = true;
    settings.channel[WM_VOLTAGE].zero_q4 = 123;
    assert(wm_curves_prepare(&curves, &settings));
    assert(wm_convert_q4(current, 819 * 16) == 32000);
    assert(wm_convert_q4(voltage, 122) == 0);
    check_segment(voltage, 123, 0, 1536 * 16, 19875, 65520);
    settings.channel[WM_CURRENT].zero_q4 = 1;
    assert(wm_curves_prepare(&curves, &settings));
    check_segment(current, 1, 0, 65519, 160000, 65520);
}

static void test_partial_and_two_point(void)
{
    wm_settings_t settings = {.channel[WM_CURRENT] = two_points};
    wm_curves_t curves;
    const wm_curve_t *current = &curves.channel[WM_CURRENT];
    assert(wm_curves_prepare(&curves, &settings));
    assert(wm_convert_q4(current, 600 * 16) == 2500);
    assert(wm_convert_q4(current, 1350 * 16) == 7500);
    assert(wm_convert_q4(current, 2100 * 16) == 15000);
    assert(wm_convert_mean(current, 600 + 1600, 2) == 5000);
    check_segment(current, 1600, 0, 16000, 5000, 17600);
    check_segment(current, 17600, 5000, 8000, 5000, 65520);

    settings.channel[WM_CURRENT].b = (wm_reference_t){0};
    /* A complete stream curve must never supply a missing meter segment. */
    settings.fast[WM_CURRENT] = (wm_fast_cal_t){
        .has_zero = true, .zero_q4 = {80, 100},
        .a = {1200, {2300, 2400}}, .b = {3200, {3400, 3500}}
    };
    assert(wm_curves_prepare(&curves, &settings));
    assert(!current->span_q4[1]);
    check_segment(current, 1600, 0, 16000, 5000, 65520);
    settings.channel[WM_CURRENT] = two_points;
    settings.channel[WM_CURRENT].a = (wm_reference_t){0};
    assert(wm_curves_prepare(&curves, &settings));
    check_segment(current, 1600, 0, 24000, 10000, 65520);
}

static void test_fractional_means(void)
{
    /* Fractional zero and references. Check even and odd sample counts
     * directly against the unsplit numerator, including means on either
     * side of the knee that would collapse to the same Q12.4 value. */
    wm_settings_t settings = {.channel[WM_VOLTAGE] = {
        .has_zero = true, .zero_q4 = 33,
        .a = {.adc_q4 = 8003, .value = 8301},
        .b = {.adc_q4 = 18954, .value = 31982}
    }};
    wm_curves_t curves;
    const wm_curve_t *voltage = &curves.channel[WM_VOLTAGE];
    assert(wm_curves_prepare(&curves, &settings));
    check_segment(voltage, 33, 0, 7970, 8301, 8003);
    check_segment(voltage, 8003, 8301, 10951, 23681, 65520);
    for (unsigned count = 1; count <= 33; ++count)
    {
        for (unsigned sum = 0; sum <= 4095 * count; ++sum)
        {
            int x = (int)(sum * 16);
            int n = (int)count;
            unsigned expected = 0;
            if (x > 8003 * n)
            {
                long long numerator = (x - 8003 * n) * 23681LL;
                expected = 8301 + (unsigned)((numerator + 10951 * n / 2) / (10951 * n));
            }
            else if (x > 33 * n)
            {
                long long numerator = (x - 33 * n) * 8301LL;
                expected = (unsigned)((numerator + 7970 * n / 2) / (7970 * n));
            }
            assert(wm_convert_mean(voltage, sum, count) == expected);
        }
    }
    assert(wm_convert_mean(voltage, 0, 0) == 0);
    assert(wm_convert_mean(voltage, 4096, 1) == 0);
}

// -----------------------------------------------------------------------------
// Rejection and overflow
// -----------------------------------------------------------------------------

static void test_invalid_settings(void)
{
    wm_settings_t settings = {.channel[WM_CURRENT] = two_points};
    wm_curves_t curves;
    assert(wm_curves_prepare(&curves, &settings));
    wm_curves_t original;
    memcpy(&original, &curves, sizeof(curves));
    const wm_channel_cal_t invalid[] = {
        {.zero_q4 = 1},
        {.has_zero = true, .zero_q4 = 65520},
        {.a = {.value = 5000}},
        {.b = {.adc_q4 = 1600}},
        {.a = {5000, 65521}},
        {.has_zero = true, .zero_q4 = 1600, .a = {5000, 1600}},
        {.has_zero = true, .zero_q4 = 1600, .b = {5000, 1599}},
        {.a = {5000, 1600}, .b = {10000, 1600}},
        {.a = {5000, 1600}, .b = {10000, 1599}},
        {.a = {5000, 1600}, .b = {5000, 1601}},
        {.a = {5000, 1600}, .b = {4999, 1601}},
        {.a = {UINT32_MAX, 65519}},
        {.a = {1000, 1600}, .b = {UINT32_MAX, 1601}},
        {.a = {UINT32_MAX, 65520}}  /* full-scale power overflows */
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        settings.channel[WM_VOLTAGE] = invalid[i];
        assert(!wm_curves_prepare(&curves, &settings));
        assert(memcmp(&curves, &original, sizeof(curves)) == 0);
    }
    settings.channel[WM_VOLTAGE] = (wm_channel_cal_t){0};
    for (unsigned policy = 0; policy <= UINT8_MAX; ++policy)
    {
        settings.font_policy = (uint8_t)policy;
        assert(wm_curves_prepare(NULL, &settings) == (policy < 4));
    }
}

static void test_arithmetic_limits(void)
{
    wm_settings_t settings = {0};
    wm_curves_t curves;
    const wm_curve_t *current = &curves.channel[WM_CURRENT];
    settings.channel[WM_VOLTAGE].a = (wm_reference_t){1000, 65520};
    settings.channel[WM_CURRENT].a = (wm_reference_t){UINT32_MAX, 65520};
    assert(wm_curves_prepare(&curves, &settings));
    check_segment(current, 0, 0, 65520, UINT32_MAX, 65520);
    /* Directly multiplying the scaled sum and reference would overflow. */
    assert(wm_convert_mean(current, UINT32_MAX, UINT32_MAX) == wm_convert_q4(current, 16));
    assert(wm_convert_mean(current, 4095 * 1048576U, 1048576) == UINT32_MAX);
    assert(wm_power_mw(50000, 160000) == 8000000);
    assert(wm_power_mw(1000, UINT32_MAX) == UINT32_MAX);
    assert(wm_power_mw(1001, 999) == 999);
}

// Direct integer division is exact here because each numerator fits 48 bits.
static void check_segment(const wm_curve_t *curve, unsigned x0, unsigned y0,
                          unsigned span, unsigned rise, unsigned end)
{
    for (unsigned x = x0; x <= end; ++x)
    {
        uint64_t expected = y0 + ((uint64_t)(x - x0) * rise + span / 2U) / span;
        assert(wm_convert_q4(curve, (uint16_t)x) == expected);
    }
}
