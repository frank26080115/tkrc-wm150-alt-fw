/* Drive the production frame scheduler against delayed DMA and compare the
 * resulting RGB565 panel with independently projected samples and glyphs. */

#include "screen/screen.h"

#include "panel.h"
#include "runtime.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define WHITE    0xFFFFU
#define DIVIDER  0xAD55U
#define VOLTS    0xFFE0U
#define AMPS     0x46FFU
#define POWER    0xF81FU
#define RED      0xF800U

static wm_runtime_snapshot_t state;
static wm_model_t history;
static bool overwrite;

static void test_layout_pixels(void);
static void test_text_replacements(void);
static void test_history_and_gaps(void);
static void test_scale_and_revision(void);
static void test_cadence(void);
static void test_footer_cycle(void);
static void test_pwm_fault_refresh(void);
static void test_slow_display(void);
static void test_invalidated_frame(void);
static void test_fast_label(void);
static void setup(bool large);
static void render(bool first);
static void put(unsigned voltage, unsigned current);
static void latest(unsigned voltage, unsigned current);
static void rules(unsigned divider);
static void bar(unsigned width);
static void column(unsigned x, unsigned top, unsigned previous, unsigned y, uint16_t color);
static void check_pattern(unsigned count, unsigned divider, unsigned voltage_range,
                          unsigned current_range);

// -----------------------------------------------------------------------------
// Meter views and edges
// -----------------------------------------------------------------------------

int main(void)
{
    test_layout_pixels();
    test_text_replacements();
    test_history_and_gaps();
    test_scale_and_revision();
    test_cadence();
    test_footer_cycle();
    test_pwm_fault_refresh();
    test_slow_display();
    test_invalidated_frame();
    test_fast_label();
    puts("WM150 RGB565 meter, plots, timing and display handoff tests passed");
    return 0;
}

static void test_layout_pixels(void)
{
    for (unsigned large = 0; large < 2; ++large)
    {
        setup(large);
        latest(2000, 4000);
        render(true);
        unsigned d = large ? 200U : 56U;
        assert(panel_windows == 1 && panel_words == 320 * 240);
        rules(d);
        bar(199);
        if (large)
        {
            panel_expect_roboto(38, PANEL_LARGE_BASELINE, "50.0", &wm_roboto_large, VOLTS);
            panel_expect_roboto(46, 101 + PANEL_LARGE_BASELINE, "160", &wm_roboto_large, AMPS);
            panel_expect_roboto(183, 18, "V", &wm_roboto_16, VOLTS);
            panel_expect_roboto(182, 119, "A", &wm_roboto_16, AMPS);
        }
        else
        {
            panel_expect_roboto(11, 56, "50.0V", &wm_roboto_16, VOLTS);
            panel_expect_roboto(14, 157, "160A", &wm_roboto_16, AMPS);
        }
        panel_expect_roboto(35, 220, "8000W", &wm_roboto_16, POWER);
        panel_expect_text(2, 229, "35mAh", &wm_unscii_8, 1, WHITE);
        panel_expect_text(128, 229, "01:02:03", &wm_unscii_8, 1, WHITE);
        panel_expect_text(270, 229, "1740us", &wm_unscii_8, 1, WHITE);
        for (unsigned x = d + 1; x < 320; ++x)
        {
            column(x, 0, 100, 100, VOLTS);
            column(x, 101, 100, 100, AMPS);
        }
        latest(0, 0);
        state.now_ms += 200;
        render(false);
        rules(d);
        bar(0);
        if (large)
        {
            panel_expect_roboto(56, PANEL_LARGE_BASELINE, "0.0", &wm_roboto_large, VOLTS);
            panel_expect_roboto(56, 101 + PANEL_LARGE_BASELINE, "0.0", &wm_roboto_large, AMPS);
        }
        else
        {
            panel_expect_roboto(20, 56, "0.0V", &wm_roboto_16, VOLTS);
            panel_expect_roboto(19, 157, "0.0A", &wm_roboto_16, AMPS);
        }
        for (unsigned row = 0; row < 100; ++row)
        {
            for (unsigned x = 0; x < (large ? 56U : 19U); ++x)
            {
                assert(!panel_pixels[row][x] && !panel_pixels[101 + row][x]);
            }
        }
        assert(panel_words < 320 * 240 * 2);
    }
}

static void test_text_replacements(void)
{
    /* Compare partial DMA windows with a clean full render. Include the
     * rounding transition at 100 A and the widest supported footer. */
    static uint16_t partial[240][320];
    for (unsigned large = 0; large < 2; ++large)
    {
        setup(large);
        latest(4095, 2498);
        state.elapsed_ms = UINT32_MAX;
        state.meter.charge_ma_us = UINT64_MAX;
        state.pwm.width_us = UINT16_MAX;
        render(true);
        panel_expect_text(2, 229, "5124095576mAh", &wm_unscii_8, 1, WHITE);
        panel_expect_text(120, 229, "1193:02:47", &wm_unscii_8, 1, WHITE);
        panel_expect_text(262, 229, "65535us", &wm_unscii_8, 1, WHITE);
        if (large)
        {
            panel_expect_roboto(38, 101 + PANEL_LARGE_BASELINE, "99.9", &wm_roboto_large, AMPS);
        }
        else
        {
            panel_expect_roboto(12, 56, "102.4", &wm_roboto_16, VOLTS);
            panel_expect_roboto(42, 72, "V", &wm_roboto_16, VOLTS);
            panel_expect_roboto(10, 157, "99.9A", &wm_roboto_16, AMPS);
        }
        state.elapsed_ms = 0;
        state.meter.charge_ma_us = 0;
        state.pwm.width_us = 900;
        latest(150, 2499);
        state.now_ms += 200;
        render(false);
        if (large)
        {
            panel_expect_roboto(46, 101 + PANEL_LARGE_BASELINE, "100", &wm_roboto_large, AMPS);
        }
        else
        {
            panel_expect_roboto(14, 157, "100A", &wm_roboto_16, AMPS);
        }
        memcpy(partial, panel_pixels, sizeof partial);
        panel_reset();
        render(true);
        assert(!memcmp(partial, panel_pixels, sizeof partial));

        /* At zero volts a current-only update leaves power and bar alone. */
        latest(0, 2498);
        state.now_ms += 200;
        render(false);
        unsigned words = panel_words;
        latest(0, 2499);
        state.now_ms += 200;
        render(false);
        assert(panel_words == words + (large ? 192 * 48 : 48 * 12));
        state.large = !large;
        render(false);
        if (state.large)
        {
            panel_expect_roboto(46, 101 + PANEL_LARGE_BASELINE, "100", &wm_roboto_large, AMPS);
            panel_expect_roboto(182, 119, "A", &wm_roboto_16, AMPS);
        }
        else
        {
            panel_expect_roboto(14, 157, "100A", &wm_roboto_16, AMPS);
        }
    }
}

static void test_history_and_gaps(void)
{
    setup(false);
    put(0, 0);
    put(400, 250);
    put(WM_HISTORY_GAP, WM_HISTORY_GAP);
    put(200, 125);
    render(true);
    column(315, 0, 100, 100, VOLTS);
    column(316, 0, 100, 99, VOLTS);
    column(317, 0, 99, 5, VOLTS);
    column(317, 101, 99, 5, AMPS);
    column(318, 0, 100, 100, VOLTS);
    column(319, 0, 100, 52, VOLTS);
    column(319, 101, 100, 52, AMPS);

    setup(false);
    for (unsigned i = 0; i < 900; ++i)
    {
        put(i * 7 % 401, i * 5 % 251);
    }
    render(true);
    check_pattern(900, 56, 10000, 10000);
    state.large = true;
    render(false);
    rules(200);
    check_pattern(900, 200, 10000, 10000);
    for (unsigned i = 900; i < 904; ++i)
    {
        put(i * 7 % 401, i * 5 % 251);
    }
    state.now_ms += 100;
    unsigned words = panel_words;
    render(false);
    assert(panel_words == words + 2 * 119 * 95);
    check_pattern(904, 200, 10000, 10000);
    state.large = false;
    render(false);
    rules(56);
    check_pattern(904, 56, 10000, 10000);
    assert(screen_stats().number_updates == 1);
}

static void test_scale_and_revision(void)
{
    setup(false);
    /* Peaks at insertion survive even when the associated samples aged out. */
    for (unsigned i = 0; i < 400; ++i)
    {
        put(i * 7 % 401, i * 5 % 251);
    }
    render(true);
    const unsigned volts[] = {10000, 25000, 25000, 50000, 50000};
    const unsigned amps[] = {10000, 20000, 40000, 80000, 160000};
    for (unsigned i = 1; i < 5; ++i)
    {
        state.meter.history.peak[WM_VOLTAGE] = volts[i] == volts[i-1] ? volts[i] : volts[i-1] + 1;
        state.meter.history.peak[WM_CURRENT] = amps[i-1] + 1;
        put((399 + i) * 7 % 401, (399 + i) * 5 % 251);
        state.now_ms += 100;
        render(false);
        check_pattern(400 + i, 56, volts[i], amps[i]);
    }
    state.large = true;
    memset(state.meter.history.peak, 0, sizeof state.meter.history.peak);
    render(false);
    check_pattern(404, 200, 50000, 160000);
    latest(4095, 4095);
    put(WM_HISTORY_GAP, WM_HISTORY_GAP);
    put(4095, 4095);
    state.now_ms += 200;
    render(false);
    column(319, 0, 100, 5, VOLTS);
    column(319, 101, 100, 5, AMPS);
    panel_expect_roboto(20, PANEL_LARGE_BASELINE, "102.4", &wm_roboto_large, VOLTS);
    panel_expect_roboto(46, 101 + PANEL_LARGE_BASELINE, "164", &wm_roboto_large, AMPS);
    panel_expect_roboto(38, 220, "OVRW", &wm_roboto_16, POWER);
    bar(199);

    /* A new calibration reprojects retained samples before the next
     * numeric latch. The newest stored Q4 pair is unchanged. */
    setup(false);
    latest(200, 125);
    put(200, 125);
    render(true);
    column(319, 0, 100, 52, VOLTS);
    state.meter.curves.channel[WM_VOLTAGE].slope_q32[0] *= 3;
    ++state.meter.revision;
    render(false);
    column(319, 0, 100, 43, VOLTS);
    column(319, 101, 100, 52, AMPS);
    panel_expect_roboto(20, 56, "5.0V", &wm_roboto_16, VOLTS);
    state.now_ms += 200;
    render(false);
    panel_expect_roboto(11, 56, "15.0V", &wm_roboto_16, VOLTS);
}

// -----------------------------------------------------------------------------
// Scheduling and transfer ownership
// -----------------------------------------------------------------------------

static void test_cadence(void)
{
    setup(false);
    state.now_ms = UINT32_MAX - 75;
    latest(1000, 500);
    render(true);
    bar(50);
    latest(2000, 1000);
    for (unsigned t = 1; t <= 1000; ++t)
    {
        ++state.now_ms;
        if (t % 25 == 0)
        {
            put(t / 25, 10);
        }
        if (t % 100 == 0)
        {
            render(false);
        }
        else
        {
            screen_meter(false);
        }
        assert(screen_stats().frames == 1 + t / 100);
        assert(screen_stats().number_updates == 1 + t / 200);
        if (t == 100)
        {
            bar(100);
            panel_expect_roboto(40, 220, "500W", &wm_roboto_16, POWER);
        }
        if (t == 200)
        {
            panel_expect_roboto(35, 220, "2000W", &wm_roboto_16, POWER);
        }
    }
    assert(!screen_stats().missed);
    unsigned words = panel_words;
    state.now_ms += 200;
    render(false);
    assert(panel_words == words);  /* No history writes and no field changed. */

    /* A flat trace can advance without changing a single pixel. */
    for (unsigned i = 0; i < WM_HISTORY_SLOTS; ++i)
    {
        put(150, 100);
    }
    state.now_ms += 100;
    render(false);
    words = panel_words;
    put(150, 100);
    state.now_ms += 100;
    render(false);
    assert(panel_words == words);
    put(400, 100);
    state.now_ms += 100;
    render(false);
    assert(panel_words == words + 263 * 95);
}

static void test_footer_cycle(void)
{
    for (unsigned large = 0; large < 2; ++large)
    {
        setup(large);
        uint32_t start = UINT32_MAX - 1500;
        state.now_ms = start;
        state.meter.energy_remainder_uw_us = 84 * (WM_UW_US_PER_WH / 100);
        render(true);
        unsigned words = panel_words;
        for (unsigned ms = 100; ms <= 4000; ms += 100)
        {
            state.now_ms = start + ms;
            render(false);
            const char *text = ms >= 2000 && ms < 4000 ? "0.84Wh" : "35mAh ";
            panel_expect_text(2, 229, text, &wm_unscii_8, 1, WHITE);
            assert(panel_words == words + (ms / 2000) * 104 * 8);
        }
        /* A stall and a layout change must not restart the cycle. */
        state.large = !state.large;
        state.now_ms = start + 14500;
        render(false);
        panel_expect_text(2, 229, "0.84Wh", &wm_unscii_8, 1, WHITE);
    }
}

static void test_pwm_fault_refresh(void)
{
    setup(false);
    render(true);
    unsigned words = panel_words;
    state.pwm = (ppm_status_t){.fault = true};
    render(false);
    assert(panel_words == words + 56 * 8);
    assert(screen_stats().number_updates == 1);
    panel_expect_text(262, 229, "PWM OFF", &wm_unscii_8, 1, RED);
    state.large = true;
    state.meter.fresh = false;
    state.now_ms += 200;
    render(false);
    panel_expect_roboto(WM_COMPACT_FONTS ? 68 : 65, PANEL_LARGE_BASELINE, "--.-", &wm_roboto_large, VOLTS);
    panel_expect_roboto(183, 18, "V", &wm_roboto_16, VOLTS);
    state.meter.fresh = true;
    state.now_ms += 200;
    render(false);
    panel_expect_text(262, 229, "PWM OFF", &wm_unscii_8, 1, RED);

    setup(false);
    render(true);
    panel_expect_text(270, 229, "1740us", &wm_unscii_8, 1, WHITE);
    put(100, 100);
    state.now_ms += 100;
    screen_meter(false);
    panel_hold = true;
    state.pwm = (ppm_status_t){.fault = true};
    state.large = true;
    screen_meter(false);
    assert(panel_busy);
    panel_hold = false;
    for (unsigned i = 0; i < 11; ++i)
    {
        screen_meter(false);
    }
    panel_expect_text(262, 229, "PWM OFF", &wm_unscii_8, 1, RED);
    render(false);
    rules(200);
    panel_expect_text(262, 229, "PWM OFF", &wm_unscii_8, 1, RED);
}

static void test_slow_display(void)
{
    setup(false);
    latest(1000, 500);
    put(100, 100);
    screen_meter(true);
    latest(2000, 4000);
    put(400, 250);
    /* Change the data underneath the transfer. The submitted frame stays
     * immutable until the next animation or an explicit invalidation. */
    render(false);
    bar(50);
    column(319, 0, 100, 75, VOLTS);
    state.now_ms += 100;
    screen_meter(false);
    panel_hold = true;
    for (unsigned i = 0; i < 10; ++i)
    {
        state.now_ms += 25;
        put(i * 40, 0);
        screen_meter(false);
    }
    assert(screen_stats().missed == 2 && screen_stats().frames == 2);
    panel_hold = false;
    render(false);
    assert(screen_stats().frames == 3 && screen_stats().number_updates == 2);
    column(319, 0, 24, 14, VOLTS);
    bar(199);
    unsigned windows = panel_windows;
    render(false);
    assert(panel_windows == windows);

    /* Change layout with outstanding DMA and a previous row still shifting. */
    state.now_ms += 100;
    put(1, 1);
    screen_meter(false);
    state.large = true;
    panel_shifting = true;
    windows = panel_windows;
    screen_meter(false);
    assert(panel_busy && panel_windows == windows);
    panel_shifting = false;
    render(false);
    assert(panel_windows == windows + 1);
    rules(200);

    /* Reissue the address window from row zero on an incomplete transfer. */
    state.large = false;
    screen_meter(false);
    panel_error = true;
    screen_meter(false);
    assert(screen_stats().transfer_errors == 1);
    render(false);
    rules(56);
}

static void test_invalidated_frame(void)
{
    setup(false);
    for (unsigned i = 0; i < WM_HISTORY_SLOTS; ++i)
    {
        put(0, 0);
    }
    overwrite = true;
    screen_meter(true);
    assert(!panel_windows && screen_stats().invalidated == 1);
    render(false);
    assert(screen_stats().frames == 1);
    column(319, 0, 52, 52, VOLTS);
}

static void test_fast_label(void)
{
    setup(true);
    screen_meter(true);
    panel_hold = true;
    assert(!screen_idle());
    panel_hold = false;
    assert(screen_idle());
    screen_fast();
    for (unsigned i = 0; i < 240; ++i)
    {
        assert(!screen_idle());
    }
    assert(screen_idle());
    panel_expect_fast();
    unsigned words = panel_words;
    assert(screen_idle() && panel_words == words && panel_windows == 2);
}

// -----------------------------------------------------------------------------
// Simulated ADC history and coherent snapshots
// -----------------------------------------------------------------------------

static void setup(bool large)
{
    panel_reset();
    state = (wm_runtime_snapshot_t){
        .large = large, .ready = true, .elapsed_ms = 3723000,
        .pwm = {.active = true, .width_us = 1740},
        .meter = {.charge_ma_us = 35 * WM_MA_US_PER_MAH, .fresh = true}
    };
    wm_settings_t settings = {0};
    /* Test gains of 25 mV and 40 mA per whole ADC count. */
    settings.channel[WM_VOLTAGE].a = (wm_reference_t){25000, 16000};
    settings.channel[WM_CURRENT].a = (wm_reference_t){40000, 16000};
    assert(wm_curves_prepare(&state.meter.curves, &settings));
    wm_model_init(&history, &state.meter.curves, 0);
}

static void render(bool first)
{
    for (unsigned i = 0; i < 600; ++i)
    {
        screen_meter(first && !i);
    }
    assert(!panel_busy);
}

static void put(unsigned voltage, unsigned current)
{
    wm_history_cursor_t *c = &state.meter.history;
    history.history_q4[WM_VOLTAGE][c->next] = voltage == WM_HISTORY_GAP ? voltage : voltage * 16U;
    history.history_q4[WM_CURRENT][c->next] = current == WM_HISTORY_GAP ? current : current * 16U;
    c->next = (c->next + 1) % WM_HISTORY_SLOTS;
    ++c->writes;
    if (c->count < WM_HISTORY_SLOTS)
    {
        ++c->count;
    }
}

static void latest(unsigned voltage, unsigned current)
{
    state.meter.filtered_q16[WM_RANK_VOLTAGE] = voltage << 16;
    state.meter.filtered_q16[WM_RANK_CURRENT] = current << 16;
}

void runtime_snapshot(wm_runtime_snapshot_t *out)
{
    *out = state;
}

bool runtime_history(const wm_history_cursor_t *cursor, unsigned age, uint16_t pair[WM_CHANNEL_COUNT])
{
    if (overwrite && age == 10)
    {
        overwrite = false;
        for (unsigned i = 0; i < 66; ++i)
        {
            put(200, 100);
        }
    }
    return wm_history_read(&history, cursor, age, pair);
}

// -----------------------------------------------------------------------------
// Reference pixel checks
// -----------------------------------------------------------------------------

static void rules(unsigned divider)
{
    for (unsigned x = 0; x < 320; ++x)
    {
        assert(panel_pixels[100][x] == DIVIDER && panel_pixels[201][x] == DIVIDER);
        assert(panel_pixels[225][x] == DIVIDER);
    }
    for (unsigned y = 0; y <= 200; ++y)
    {
        assert(panel_pixels[y][divider] == DIVIDER);
    }
    for (unsigned y = 202; y <= 224; ++y)
    {
        assert(panel_pixels[y][120] == DIVIDER);
    }
}

static void bar(unsigned width)
{
    for (unsigned y = 202; y <= 224; ++y)
    {
        assert(panel_pixels[y][120] == DIVIDER);
        for (unsigned i = 1; i <= 199; ++i)
        {
            bool filled = y >= 203 && y <= 223 && i <= width;
            assert(panel_pixels[y][120 + i] == (filled ? POWER : 0));
        }
    }
}

static void column(unsigned x, unsigned top, unsigned previous, unsigned y, uint16_t color)
{
    if (previous == 100)
    {
        previous = y;
    }
    for (unsigned row = 0; row < 100; ++row)
    {
        bool lit = (previous <= row && row <= y) || (y <= row && row <= previous);
        bool dot = x < 319 && (319 - x) % 40 == 0 && row >= 5 && row % 2 == 1;
        uint16_t background = dot ? 0x2104U : 0;
        assert(panel_pixels[top + row][x] == (lit ? color : background));
    }
}

static void check_pattern(unsigned count, unsigned divider, unsigned voltage_range,
                          unsigned current_range)
{
    unsigned prev_v = 100, prev_i = 100;
    for (unsigned x = divider + 1; x <= 319; ++x)
    {
        unsigned index = count - 320 + x;
        unsigned v = (index * 7 % 401) * 25;
        unsigned a = (index * 5 % 251) * 40;
        unsigned yv = 99U - (unsigned)(94.0 * v / voltage_range + 0.5);
        unsigned ya = 99U - (unsigned)(94.0 * a / current_range + 0.5);
        column(x, 0, prev_v, yv, VOLTS);
        column(x, 101, prev_i, ya, AMPS);
        prev_v = yv;
        prev_i = ya;
    }
}
