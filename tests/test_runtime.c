/* Simulate a complete application boot and foreground/interrupt interleaving.
 * The meter, calibration, settings codec, servo and fast queue are production C. */

#include "runtime.h"

#include "usb_cli/cli.h"
#include "screen/lcd.h"
#include "middle/adc.h"
#include "middle/io_utils.h"
#include "middle/settings_flash.h"
#include "panel.h"
#include "ppm/hardware.h"
#include "screen/screen.h"
#include "usb_cli/stream.h"
#include "sys_utils.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Simulated board and test declarations
// -----------------------------------------------------------------------------

static uint8_t pages[2][WM_SETTINGS_PAGE_SIZE];
static uint16_t scan[WM_RANK_COUNT];
static uint32_t now, flash_delay;
static unsigned ranks, writes, starts, cli_calls, draws;
static uint32_t table_hz;
static bool fail_start, fail_write, early, fast_command, output_enabled;
static bool usb, panel, seeded, presented;
static uint8_t first_seed;
static uint32_t overlay_ms;
static unsigned pages_read;

static void test_boot(void);
static void test_pa8_release(void);
static void test_meter_and_windows(void);
static void test_scan_time(void);
static void test_capture(void);
static void test_capture_to_fast(void);
static void test_calibration_failures(void);
static void finish_calibration(void);
static void test_saves(void);
static void test_faults(void);
static void test_fast_entry(void);
static void test_failed_display_handoff(void);
static void test_failed_restart(void);
static void prepare(bool blank);
static void boot(void);
static void enter_meter(void);
static void finish_fast_image(void);
static wm_runtime_snapshot_t snapshot(void);
static wm_session_t settings(void);
static void tick(void);
static void complete(void);
static void advance(unsigned ms);
static wm_completion_t save(wm_save_action_t action);
static void dma_error(void);
static uint8_t *page(uint32_t address);

// -----------------------------------------------------------------------------
// Startup, wall time and publication
// -----------------------------------------------------------------------------

int main(void)
{
    test_boot();
    test_pa8_release();
    test_meter_and_windows();
    test_scan_time();
    test_capture();
    test_capture_to_fast();
    test_calibration_failures();
    test_saves();
    test_faults();
    test_fast_entry();
    test_failed_display_handoff();
    test_failed_restart();
    puts("WM150 live runtime tests passed");
    return 0;
}

static void test_boot(void)
{
    /* Store every policy with the real codec. Boot and let PB0 cross the
     * decision threshold while the presentation is on screen. */
    for (unsigned bits = 0; bits < 32; ++bits)
    {
        prepare(true);
        wm_font_policy_t policy = (bits / 2U) % 4U;
        wm_session_t s;
        assert(wm_session_boot(&s) == WM_STORE_OK);
        assert(wm_session_stage_layout(&s, policy));
        assert(wm_session_write(&s, WM_SAVE_LAYOUT) == WM_STORE_OK);
        prepare(false);
        now = UINT32_MAX - 1000U;
        for (unsigned i = 0; i < WM_RANK_COUNT; ++i)
        {
            scan[i] = (bits >> i) & 1U;
        }
        if (bits & 1U)
        {
            scan[WM_RANK_KNOB] += 4000;
        }
        early = bits & 2U;  /* DMA can preempt adc_start's return. */
        runtime_boot();
        assert(!runtime_start_stream(WM_FAST, 0) && !runtime_save(WM_SAVE_LAYOUT));
        assert(!snapshot().ready && !writes && !cli_calls);
        if (!early)
        {
            runtime_poll();
            assert(!seeded && ppm_mock_low());
            complete();
        }
        assert(!ppm_mock_starts && ppm_mock_input());
        advance(21);
        assert(ppm_mock_starts == 1 && ppm_mock_first_compare == ((bits & 1U) ? 900U : 2100U));
        scan[WM_RANK_KNOB] = (bits & 1U) ? 2047 : 2048;
        scan[0] ^= 1;
        complete();
        enter_meter();
        assert(first_seed == bits && draws == (policy == WM_FONT_RANDOM ? 2U : 1U));
        bool large = policy == WM_FONT_LARGE ||
                     (policy == WM_FONT_KNOB && !(bits & 1U)) ||
                     (policy == WM_FONT_RANDOM && (bits & 1U));
        assert(snapshot().large == large && snapshot().pwm.active);
        assert(panel_pixels[0][large ? 200 : 56] == 0xAD55);
        assert(snapshot().elapsed_ms == 2090U && snapshot().meter.history.writes == 83);
        scan[WM_RANK_KNOB] = large ? 0 : 4095;
        advance(100);
        runtime_poll();
        assert(snapshot().large == large && settings().working.font_policy == policy);
    }
}

static void test_pa8_release(void)
{
    prepare(true);
    ppm_mock_external_high = true;
    runtime_boot();
    complete();
    enter_meter();
    assert(snapshot().meter.fresh && !snapshot().pwm.fault && !snapshot().pwm.active);
    assert(ppm_mock_input() && !runtime_set_pwm(1500));
    panel_expect_text(262, 229, "PWM OFF", &wm_unscii_8, 1, 0xF800);
    assert(runtime_start_stream(WM_LOG_CSV, 0));
    advance(25);
    wm_log_window_t window;
    assert(runtime_log_close(&window) && !window.pwm_us);
    ppm_mock_external_high = false;
    advance(20);
    assert(!ppm_mock_starts && ppm_mock_input());
    advance(1);
    assert(ppm_mock_starts == 1 && snapshot().pwm.active);
    for (unsigned i = 0; i < 11; ++i)
    {
        runtime_poll();
    }
    panel_expect_text(270, 229, "1740us", &wm_unscii_8, 1, 0xFFFF);

    /* Fast mode freezes a pending release too, even during LCD handoff. */
    prepare(true);
    ppm_mock_external_high = true;
    runtime_boot();
    complete();
    enter_meter();
    assert(runtime_start_stream(WM_FAST, 0));
    ppm_mock_external_high = false;
    advance(25);
    runtime_poll();
    finish_fast_image();
    complete();
    runtime_poll();
    complete();
    assert(ranks == 2 && ppm_mock_input() && !ppm_mock_starts && !snapshot().pwm.active);
}

static void test_meter_and_windows(void)
{
    boot();
    wm_runtime_snapshot_t frame = snapshot();
    assert(frame.fresh_mask == 31 && frame.ranks == 5 && frame.pwm.width_us == 1740);
    assert(!frame.large && settings().store.boot_main == WM_PAGE_ERASED && !writes);
    assert(wm_live_values(&frame.meter).current_ma == (WM_FAST_DUAL_ADC ? 40707 : 40549));
    assert(runtime_start_stream(WM_LOG_CSV, 0));
    assert(!runtime_capture(WM_CURRENT, WM_POINT_ZERO, 0) && !runtime_save(WM_SAVE_LAYOUT));
    assert(!runtime_stop_stream(WM_ADC_CSV));

    /* Block foreground consumption for 135 ms. Every scan is counted and
     * both channels close on the actual emission tick, including impulses. */
    unsigned before = screen_stats().frames;
    scan[WM_RANK_CURRENT] = 4095;
    complete();
    scan[WM_RANK_CURRENT] = 0;
    complete();
    scan[WM_RANK_CURRENT] = 819;
    advance(135);
    wm_log_window_t w;
    assert(runtime_log_close(&w) && w.millis == now);
    assert(w.raw[WM_CURRENT].minimum == 0 && w.raw[WM_CURRENT].maximum == 4095);
    assert(w.raw[WM_CURRENT].count == snapshot().meter.sequence - frame.meter.sequence);
    assert(w.raw[WM_VOLTAGE].count == w.raw[WM_CURRENT].count);
    assert(w.charge_ma_us == snapshot().meter.charge_ma_us && screen_stats().frames == before);
    assert(snapshot().meter.history.writes - frame.meter.history.writes == 6);
    uint16_t pair[2];
    frame = snapshot();
    assert(runtime_history(&frame.meter.history, 0, pair));
    assert(pair[WM_VOLTAGE] == scan[WM_RANK_VOLTAGE] * 16U);
    assert(runtime_start_stream(WM_ADC_CSV, 0) && !runtime_log_close(&w));
    assert(!runtime_stop_stream(WM_LOG_CSV) && runtime_start_stream(WM_LOG_CSV, 0));
    complete();
    assert(runtime_log_close(&w) && w.raw[WM_CURRENT].count == 1);
    assert(runtime_stop_stream(WM_LOG_CSV));
    assert(runtime_start_stream(WM_ADC_CSV, 0));
    runtime_session_lost();
    assert(snapshot().stream == WM_INTERACTIVE && !runtime_stop_stream(WM_ADC_CSV));
    runtime_poll();
    assert(screen_stats().frames == before + 1 && !snapshot().adc_faults);
}

static void test_scan_time(void)
{
    boot();
    assert(runtime_capture(WM_CURRENT, WM_POINT_B, 12000));
    advance(105);
    finish_calibration();
    wm_completion_t event;
    assert(runtime_take_completion(&event) && event.ok);

    /* Ten seconds with 25 ms window boundaries, then a half second with
     * no foreground work. Tick and scan callbacks are distinct clocks. */
    wm_runtime_snapshot_t start = snapshot();
    assert(runtime_start_stream(WM_LOG_CSV, 0));
    uint32_t rows = 0, readings = 0;
    for (unsigned i = 1; i <= 100000; ++i)
    {
        uint32_t ms = i * WM_FULL_SCAN_US / 1000U;
        if (now - start.now_ms < ms)
        {
            tick();
        }
        complete();
        if (rows < 400 && ms >= (rows + 1U) * 25U)
        {
            wm_log_window_t window;
            assert(runtime_log_close(&window));
            assert(window.millis - start.now_ms == ++rows * 25U);
            assert(wm_log_values(&window, WM_CURRENT).mean == 12000);
            readings += window.raw[WM_CURRENT].count;
        }
    }
    wm_runtime_snapshot_t end = snapshot();
    assert(rows == 400 && end.elapsed_ms - start.elapsed_ms == 10500);
    assert(end.meter.sequence - start.meter.sequence == 100000);
    assert(end.meter.history.writes - start.meter.history.writes == 420);
    assert(end.meter.charge_ma_us - start.meter.charge_ma_us == 35 * WM_MA_US_PER_MAH);
    wm_log_window_t last;
    assert(runtime_log_close(&last) && readings + last.raw[WM_CURRENT].count == 100000);
}

// -----------------------------------------------------------------------------
// Calibration and settings
// -----------------------------------------------------------------------------

static void test_capture(void)
{
    boot();
    wm_completion_t event;
    assert(runtime_capture(WM_CURRENT, WM_POINT_B, 5000));
    assert(!runtime_capture(WM_CURRENT, WM_POINT_A, 10000));
    assert(!runtime_save(WM_SAVE_LAYOUT) && !runtime_layout(WM_FONT_LARGE));
    assert(!runtime_cancel() && !runtime_start_stream(WM_FAST, 0));
    assert(!runtime_clear(WM_CURRENT, WM_POINT_A));
    assert(!snapshot().pwm.active);
    for (unsigned i = 0; i < 32; ++i)
    {
        complete();
    }
    assert(!settings().capture.count);
    for (unsigned i = 0; i < 952; ++i)
    {
        if (i % 10U == 0)
        {
            tick();
        }
        scan[WM_RANK_CURRENT] = 900U + (i & 1U);
        complete();
    }
    runtime_poll();
    assert(!runtime_take_completion(&event) && !snapshot().meter.revision);
    complete();
    advance(2);
    assert(settings().capture.count == 953);
    early = true; /* Each adc_start may deliver its first DMA half immediately. */
    finish_calibration();
    assert(!runtime_start_stream(WM_LOG_CSV, 0));
    assert(runtime_take_completion(&event) && event.capture && event.ok);
    assert(!runtime_take_completion(&event) && snapshot().meter.revision == 1);
    assert(settings().working.channel[WM_CURRENT].b.adc_q4 == 900U * 16U + 8U);
    wm_fast_cal_t f = settings().working.fast[WM_CURRENT];
    assert(f.b.value == 5000 && f.b.adc_q4[0] == 901 * 16 && f.b.adc_q4[1] == 901 * 16);
    assert(runtime_clear(WM_CURRENT, WM_POINT_B) && snapshot().meter.revision == 2);
    assert(!settings().working.fast[WM_CURRENT].b.value);
    assert(settings().working.fast_dual == WM_FAST_DUAL_ADC);
    assert(runtime_cancel() && snapshot().meter.revision == 3);

    assert(runtime_capture(WM_VOLTAGE, WM_POINT_ZERO, 0));
    complete();
    runtime_session_lost();
    assert(runtime_take_completion(&event) && !event.ok && event.capture);
    assert(runtime_capture(WM_CURRENT, WM_POINT_ZERO, 0));
    scan[WM_RANK_CURRENT] = 4095;
    advance(5);
    runtime_poll();
    assert(runtime_take_completion(&event) && !event.ok);
    assert(runtime_capture(WM_VOLTAGE, WM_POINT_A, 12000));
    complete();
    dma_error();
    runtime_poll();
    assert(runtime_take_completion(&event) && !event.ok && snapshot().pwm.fault);
    assert(snapshot().meter.revision == 3 && !writes);
}

/* A stopped table stays frozen until foreground service switches it.
 * Advance time well past the requested sample counts at each rate. */
static void finish_calibration(void)
{
    assert(!ranks && !snapshot().pwm.active);
    for (unsigned i = 0; i < 2; ++i)
    {
        runtime_poll();
        assert(ranks == 2 && table_hz == (i ? 100000U : 10000U));
        assert(!snapshot().pwm.active && !runtime_fast_hz() && !runtime_fast_available());
        advance(115);
        assert(!ranks && !snapshot().pairs);
    }
    runtime_poll();
    assert(ranks == 5 && !table_hz);
    complete();
    runtime_poll();
    assert(snapshot().pwm.active && !snapshot().adc_faults && snapshot().meter.fresh);
}

static void test_capture_to_fast(void)
{
    prepare(true);
    scan[WM_RANK_KNOB] = 0;
    runtime_boot();
    complete();
    enter_meter();
    assert(snapshot().pwm.width_us == 2100);
    assert(runtime_capture(WM_CURRENT, WM_POINT_B, 5000));
    scan[WM_RANK_KNOB] = WM_ADC_FULL_SCALE;
    advance(105);
    finish_calibration();
    wm_completion_t event;
    assert(runtime_take_completion(&event) && event.ok);

    /* PB0 has moved while paused. No further meter scan before the hold. */
    wm_runtime_snapshot_t frame = snapshot();
    assert(wm_filtered_q4(&frame.meter, WM_RANK_KNOB) == 53018);
    assert(frame.pwm.width_us == 991 && TIMER_CH0CV(TIMER0) == 991);
    assert(runtime_start_stream(WM_FAST, 0));
    complete();
    assert(snapshot().pwm.width_us == 991 && TIMER_CH0CV(TIMER0) == 991);
}

static void test_calibration_failures(void)
{
    for (unsigned fault = 0; fault < 6; ++fault)
    {
        boot();
        assert(runtime_set_pwm(1525) && runtime_capture(WM_CURRENT, WM_POINT_A, 2000));
        scan[WM_RANK_CURRENT] = 135;
        advance(105);
        runtime_poll();
        assert(table_hz == 10000U && !snapshot().pwm.active);
        scan[WM_RANK_CURRENT] = 145;
        advance(115);
        fail_start = fault == 3;
        runtime_poll();
        if (!fail_start)
        {
            assert(table_hz == 100000U);
        }
        switch (fault)
        {
        case 0:
            runtime_session_lost();
            break;
        case 1:
            scan[WM_RANK_CURRENT] = 4095;
            advance(20);
            break;
        case 2:
            dma_error();
            break;
        case 3: /* Failed switch to high rate. */
            fail_start = false;
            break;
        case 4: /* Failed restoration of the normal scan. */
            advance(115);
            fail_start = true;
            break;
        case 5: /* Zero ADC cannot define a nonzero reference. */
            scan[WM_RANK_CURRENT] = 0;
            advance(115);
            break;
        }
        runtime_poll();
        if (fault == 4)
        {
            assert(!ranks);
            fail_start = false;
            runtime_poll();
            advance(10);
            runtime_poll();
        }
        assert(ranks == 5 && !table_hz && !snapshot().pwm.active);
        complete();
        runtime_poll();
        wm_completion_t event;
        if (!fault)
        {
            assert(!runtime_take_completion(&event) && !snapshot().busy);
        }
        else
        {
            assert(runtime_take_completion(&event) && !event.ok && event.capture);
        }
        assert(!snapshot().pairs && !snapshot().meter.revision && !writes);
        wm_session_t s = settings();
        assert(!wm_session_calibration_dirty(&s));
        assert(wm_has_fast_calibration(&s.working) == WM_FAST_DUAL_ADC);
        if (fault >= 2 && fault <= 4)
        {
            assert(snapshot().pwm.fault && ppm_mock_low());
        }
        else
        {
            assert(snapshot().pwm.active && snapshot().pwm.width_us == 1525);
        }
    }
}

static void test_saves(void)
{
    boot();
    assert(runtime_layout(WM_FONT_LARGE) && snapshot().large);
    assert(runtime_layout(WM_FONT_KNOB) && snapshot().large);
    assert(!runtime_layout((wm_font_policy_t)4));
    assert(save(WM_SAVE_LAYOUT).ok && writes == 2 && !memcmp(pages[0], pages[1], sizeof pages[0]));
    assert(settings().store.committed.font_policy == WM_FONT_KNOB);
    assert(runtime_layout(WM_FONT_SMALL) && !snapshot().large);
    assert(runtime_clear(WM_CURRENT, WM_POINT_B));
    assert(runtime_capture(WM_CURRENT, WM_POINT_A, 5000));
    advance(105);
    finish_calibration();
    wm_completion_t event;
    assert(runtime_take_completion(&event) && event.ok);
    assert(save(WM_SAVE_CALIBRATION).ok && writes == 4);
    assert(settings().store.committed.font_policy == WM_FONT_KNOB);
    assert(settings().store.committed.channel[WM_CURRENT].a.value == 5000);
    fail_write = true;
    event = save(WM_SAVE_LAYOUT);
    assert(!event.ok && event.restarted && event.storage == WM_STORE_DEGRADED);
    assert(snapshot().pwm.active && !snapshot().adc_faults && snapshot().meter.fresh);

    /* Boot repair finishes before ADC starts. A deliberate erase should
     * keep RAM live but require a reboot before accepting more edits. */
    prepare(false);
    runtime_boot();
    assert(writes == 1 && settings().store.boot_backup == WM_PAGE_ERASED);
    assert(settings().store.health == WM_STORE_OK && !memcmp(pages[0], pages[1], sizeof pages[0]));
    complete();
    enter_meter();
    assert(save(WM_DESTROY_SETTINGS).ok && !runtime_save(WM_SAVE_LAYOUT));
    assert(settings().store.destroyed && snapshot().pwm.active);
    prepare(false);
    runtime_boot();
    assert(!settings().store.has_record && !writes && settings().working.font_policy == WM_FONT_SMALL);
}

static wm_completion_t save(wm_save_action_t action)
{
    wm_completion_t event;
    unsigned before = writes;
    advance(100);
    runtime_poll();
    assert(panel_busy);
    panel_hold = true;
    assert(runtime_save(action));
    runtime_poll();
    advance(4);
    assert(!runtime_take_completion(&event) && !runtime_start_stream(WM_FAST, 0));
    assert(writes == before && ranks == 5);
    panel_hold = false;
    panel_shifting = true;
    runtime_poll();
    complete();
    assert(ranks == 5 && writes == before);
    panel_shifting = false;
    runtime_poll();
    assert(ranks == 5 && writes == before);
    complete();
    wm_runtime_snapshot_t prior = snapshot();
    assert(!ranks && !prior.meter.fresh && prior.pwm.active);
    advance(26);
    runtime_poll();
    assert(ranks == 5 && !runtime_take_completion(&event));
    wm_runtime_snapshot_t armed = snapshot();
    assert(!armed.meter.fresh && armed.pwm.width_us == prior.pwm.width_us);
    assert(armed.meter.charge_ma_us == prior.meter.charge_ma_us);
    assert(armed.meter.energy_wh == prior.meter.energy_wh);
    assert(armed.meter.energy_remainder_uw_us == prior.meter.energy_remainder_uw_us);
    assert(armed.elapsed_ms - prior.elapsed_ms == 26U + 37U * (writes - before));
    /* One noisy restart sample must not relearn the low endpoint. */
    uint16_t knob = scan[WM_RANK_KNOB];
    scan[WM_RANK_KNOB] = 0;
    complete();
    scan[WM_RANK_KNOB] = knob;
    assert(snapshot().pwm.low_q4 == armed.pwm.low_q4);
    runtime_poll();
    assert(runtime_take_completion(&event) && !event.capture);
    assert(!runtime_take_completion(&event));
    wm_runtime_snapshot_t resumed = snapshot();
    uint16_t pair[2];
    assert(resumed.meter.fresh && resumed.meter.sequence == prior.meter.sequence + 1);
    assert(!runtime_history(&resumed.meter.history, 0, pair));
    assert(!resumed.adc_faults && resumed.pwm.active);
    return event;
}

// -----------------------------------------------------------------------------
// Independent fault paths and terminal fast mode
// -----------------------------------------------------------------------------

static void test_faults(void)
{
    prepare(true);
    fail_start = true;
    runtime_boot();
    assert(snapshot().pwm.fault && ppm_mock_low() && !ranks);
    enter_meter();
    assert(!snapshot().meter.fresh && first_seed == 0);
    fail_start = false;
    advance(10);
    runtime_poll();
    complete();
    assert(snapshot().meter.fresh && ppm_mock_low() && snapshot().pwm.fault);

    prepare(true);
    runtime_boot();
    tick();
    tick();
    tick();
    assert(snapshot().adc_faults == 1 && ppm_mock_low() && !ranks);

    boot();
    assert(runtime_start_stream(WM_LOG_CSV, 0));
    advance(80);
    assert(!snapshot().adc_faults && snapshot().pwm.active);
    unsigned seq = snapshot().meter.sequence;
    tick();
    tick();
    tick();
    assert(!ranks && ppm_mock_low() && snapshot().pwm.fault);
    runtime_scan_isr(scan, WM_RANK_COUNT);  /* Late IRQ after shutdown. */
    assert(!snapshot().meter.fresh && snapshot().meter.sequence == seq);
    for (unsigned i = 0; i < 11; ++i)
    {
        runtime_poll();
    }
    panel_expect_text(262, 229, "PWM OFF", &wm_unscii_8, 1, 0xF800);
    advance(10);
    runtime_poll();
    assert(ranks == 5);
    scan[WM_RANK_KNOB] = 0;
    complete();
    wm_log_window_t w;
    assert(!runtime_log_close(&w));
    complete();
    assert(runtime_log_close(&w) && w.raw[WM_CURRENT].count == 1);
    assert(runtime_stop_stream(WM_LOG_CSV) && runtime_layout(WM_FONT_LARGE));
    assert(snapshot().pwm.fault && ppm_mock_low() && ppm_mock_starts == 1);
    for (unsigned i = 0; i < 241; ++i)
    {
        runtime_poll();
    }
    assert(panel_pixels[0][200] == 0xAD55);
    panel_expect_text(262, 229, "PWM OFF", &wm_unscii_8, 1, 0xF800);
    assert(runtime_start_stream(WM_FAST, 0));
    runtime_poll();
    finish_fast_image();
    complete();
    runtime_poll();
    complete();
    assert(ranks == 2 && ppm_mock_low() && snapshot().pwm.fault);

    boot();
    assert(!snapshot().pwm.fault);
    panel_expect_text(270, 229, "1740us", &wm_unscii_8, 1, 0xFFFF);
    runtime_scan_isr(scan, 2);  /* Wrong scan table. */
    assert(snapshot().adc_faults == 1 && ppm_mock_low());
}

static void test_failed_restart(void)
{
    for (unsigned timeout = 0; timeout < 2; ++timeout)
    {
        boot();
        assert(runtime_save(WM_SAVE_CALIBRATION));
        runtime_poll();
        complete();
        fail_start = !timeout;
        runtime_poll();
        if (timeout)
        {
            assert(ranks == 5);
            tick();
            tick();
            tick();
            runtime_poll();
        }
        wm_completion_t event;
        assert(runtime_take_completion(&event) && event.storage == WM_STORE_OK);
        assert(!event.restarted && !event.ok && ppm_mock_low() && writes == 2);
        fail_start = false;
        advance(10);
        runtime_poll();
        complete();
        assert(snapshot().meter.fresh && snapshot().pwm.fault && ppm_mock_low());
    }
}

static void test_fast_entry(void)
{
    for (wm_stream_t from = WM_INTERACTIVE; from <= WM_ADC_CSV; ++from)
    {
        boot();
        if (from != WM_INTERACTIVE)
        {
            assert(runtime_start_stream(from, 0));
        }
        assert(!runtime_start_stream(WM_FAST, 125000));
        assert(!runtime_start_stream(WM_FAST, 200000));
        assert(!runtime_start_stream(WM_ADC_CSV, 50000));
        assert(!runtime_fast_hz() && snapshot().stream == from);
        advance(100);
        runtime_poll();  /* Start a real plot window before the command. */
        assert(panel_busy);
        wm_runtime_snapshot_t prior = snapshot();
        assert(prior.pwm.width_us == 1740);
        panel_hold = fast_command = true;
        unsigned calls = cli_calls, frames = screen_stats().frames, windows = panel_windows;
        runtime_poll();
        assert(snapshot().stream == WM_FAST && cli_calls == calls + 1);
        assert(!runtime_start_stream(WM_LOG_CSV, 0) && !runtime_stop_stream(WM_FAST));
        assert(!runtime_layout(WM_FONT_LARGE) && !runtime_save(WM_SAVE_LAYOUT));
        assert(!runtime_capture(WM_VOLTAGE, WM_POINT_A, 10000));
        scan[WM_RANK_KNOB] = 4095;
        advance(50);
        runtime_poll();
        assert(panel_windows == windows && ranks == 5);
        panel_hold = false;
        runtime_poll();
        assert(panel_windows == windows + 1 && ranks == 5);
        finish_fast_image();
        complete();
        assert(!ranks);
        runtime_poll();
        assert(ranks == 2 && starts == 2 && !snapshot().fresh_mask);
        assert(runtime_fast_hz() == WM_FAST_DEFAULT_HZ);
        wm_log_window_t w;
        assert(!runtime_log_close(&w));
        uint8_t bytes[60];
        assert(!runtime_fast_read(bytes, sizeof bytes));
        unsigned elapsed_us = 0;
        for (unsigned i = 0; i < 12000; i += WM_FAST_BATCH_PAIRS)
        {
            scan[WM_RANK_VOLTAGE] = i % 2 ? 0 : 4095;
            scan[WM_RANK_CURRENT] = (i * 997U) & 4095U;
            complete();
            elapsed_us += WM_FAST_BATCH_PAIRS * WM_FAST_DEFAULT_PAIR_US;
            if (elapsed_us >= 1000)
            {
                elapsed_us -= 1000;
                tick();
                runtime_poll();
            }
            assert(runtime_fast_read(bytes, sizeof bytes) == sizeof bytes);
            assert((bytes[0] | ((bytes[1] & 63U) << 6)) == scan[WM_RANK_VOLTAGE]);
            assert(((bytes[2] & 63U) | ((bytes[3] & 63U) << 6)) == scan[WM_RANK_CURRENT]);
        }
        for (unsigned i = 0; i < 495; i += WM_FAST_BATCH_PAIRS)
        {
            complete();
        }
        assert(snapshot().dropped == 15 && snapshot().pairs == 12495);
        runtime_session_lost();
        assert(snapshot().discarded == 480 && !runtime_fast_read(bytes, sizeof bytes));
        dma_error();
        assert(!ranks && snapshot().pwm.active && !snapshot().fresh_mask);
        fail_start = true;
        advance(10);
        runtime_poll();
        assert(!ranks && snapshot().stream == WM_FAST);
        fail_start = false;
        advance(10);
        runtime_poll();
        assert(ranks == 2);
        tick();
        tick();
        tick();
        assert(!ranks);
        advance(10);
        runtime_poll();
        assert(ranks == 2);
        complete();
        assert(runtime_fast_read(bytes, sizeof bytes) == sizeof bytes);
        wm_runtime_snapshot_t result = snapshot();
        assert(result.fresh_mask == 6 && !result.meter.fresh && result.adc_faults == 3);
        assert(result.meter.sequence == prior.meter.sequence);
        assert(result.meter.charge_ma_us == prior.meter.charge_ma_us);
        assert(result.meter.energy_wh == prior.meter.energy_wh);
        assert(result.meter.energy_remainder_uw_us == prior.meter.energy_remainder_uw_us);
        assert(result.meter.history.writes == prior.meter.history.writes);
        assert(result.pwm.active && result.pwm.width_us == 1740);
        assert(result.pwm.low_q4 == prior.pwm.low_q4 && result.pwm.high_q4 == prior.pwm.high_q4);
        assert(cli_calls == calls + 1 && screen_stats().frames == frames && panel_windows == windows + 1);
        panel_expect_fast();
        prepare(true);
        scan[WM_RANK_KNOB] = 3686;
        runtime_boot();
        advance(21);
        assert(ranks == 5 && snapshot().pwm.width_us == 900 && !snapshot().pairs);
    }
}

static void test_failed_display_handoff(void)
{
    boot();
    assert(runtime_start_stream(WM_FAST, 0));
    for (unsigned attempt = 0; attempt < 2; ++attempt)
    {
        runtime_poll();
        assert(panel_busy && ranks == 5);
        panel_error = true;
        runtime_poll();
        assert(!panel_busy);
    }
    assert(screen_stats().transfer_errors == 2);
    complete();
    assert(!ranks);
    runtime_poll();
    assert(ranks == 2 && snapshot().stream == WM_FAST && snapshot().pwm.width_us == 1740);
}

// -----------------------------------------------------------------------------
// Simulated foreground and interrupt scheduling
// -----------------------------------------------------------------------------

static void prepare(bool blank)
{
    if (blank)
    {
        memset(pages, 0xff, sizeof pages);
    }
    now = flash_delay = ranks = writes = starts = cli_calls = draws = 0;
    pages_read = 0;
    fail_start = fail_write = early = fast_command = output_enabled = false;
    usb = panel = seeded = presented = false;
    first_seed = 255;
    scan[0] = scan[3] = 0;
    scan[WM_RANK_VOLTAGE] = 1200;
    scan[WM_RANK_CURRENT] = 819;
    scan[WM_RANK_KNOB] = 1432;
    ppm_mock_reset();
    panel_reset();
    setup_pulse_timer0();
}

static void boot(void)
{
    prepare(true);
    runtime_boot();
    complete();
    enter_meter();
}

static void enter_meter(void)
{
    runtime_poll();
    assert(presented && seeded && !cli_calls && !panel_windows);
    advance(1999);
    runtime_poll();
    assert(!cli_calls && !panel_windows && !snapshot().ready);
    advance(1);
    runtime_poll();
    assert(snapshot().ready && cli_calls == 1 && panel_windows == 1);
    for (unsigned i = 0; i < 240; ++i)
    {
        runtime_poll();
    }
    assert(!panel_busy && panel_words == 320 * 240);
}

static void finish_fast_image(void)
{
    /* The final SPI bit must leave the pin before stopping the full table. */
    panel_shifting = true;
    for (unsigned i = 0; i < 240; ++i)
    {
        runtime_poll();
    }
    assert(panel_busy && ranks == 5);
    complete();
    assert(ranks == 5);
    panel_shifting = false;
    runtime_poll();
    assert(!panel_busy);
    panel_expect_fast();
}

static wm_runtime_snapshot_t snapshot(void)
{
    wm_runtime_snapshot_t result;
    runtime_snapshot(&result);
    assert(!irq_mask);
    return result;
}

static wm_session_t settings(void)
{
    wm_session_t s;
    runtime_session(&s);
    return s;
}

static void tick(void)
{
    assert(!irq_mask);
    TIMER_CNT(TIMER0) = (TIMER_CNT(TIMER0) + 1000U) % 20000U;
    runtime_tick_isr(++now);
}

static void complete(void)
{
    assert(!irq_mask && ranks);
    __disable_irq();
    if (ranks == 2)
    {
        uint16_t block[WM_FAST_DMA_WORDS];
        for (unsigned i = 0; i < WM_FAST_BATCH_PAIRS; ++i)
        {
            block[2 * i] = scan[WM_RANK_VOLTAGE];
            block[2 * i + 1] = scan[WM_RANK_CURRENT];
        }
        runtime_scan_isr(block, WM_FAST_DMA_WORDS);
    }
    else
    {
        runtime_scan_isr(scan, ranks);
    }
    __set_PRIMASK(0);
}

static void advance(unsigned ms)
{
    for (unsigned t = 0; t < ms; ++t)
    {
        tick();
        unsigned period = ranks == 2 ? WM_FAST_BATCH_PAIRS * (1000000U / table_hz) : WM_FULL_SCAN_US;
        unsigned n = (t + 1U) * 1000U / period - t * 1000U / period;
        while (ranks && n--)
        {
            complete();
        }
    }
}

static void dma_error(void)
{
    __disable_irq();
    runtime_adc_fault_isr();
    __set_PRIMASK(0);
}

uint32_t get_tick_ms(void)
{
    return now;
}

void sync_tick_ms(void)
{
    now += flash_delay;
    flash_delay = 0;
}

bool adc_start(uint32_t fast_hz)
{
    assert(!ranks && !irq_mask && !flash_delay && usb && panel && output_enabled);
    ++starts;
    if (fail_start)
    {
        return false;
    }
    assert(!fast_hz || fast_hz == WM_FAST_DEFAULT_HZ || fast_hz == 10000 || fast_hz == 100000);
    table_hz = fast_hz;
    ranks = fast_hz ? 2 : 5;
    if (early)
    {
        complete();
    }
    return true;
}

void adc_stop(void)
{
    ranks = 0;
}

// -----------------------------------------------------------------------------
// Simulated USB, LCD and flash
// -----------------------------------------------------------------------------

/* This suite reads the acquisition queue directly. test_cli runs CDC. */
void stream_fast_poll(void) {}

void cli_init(void)
{
    assert(!usb && !ranks);
    usb = true;
}

bool cli_session_changed(void)
{
    return false;
}

void cli_process(void)
{
    assert(!irq_mask && presented && now - overlay_ms >= 2000U);
    ++cli_calls;
    if (fast_command)
    {
        assert(runtime_start_stream(WM_FAST, 0));
        fast_command = false;
    }
}

void lcd_init(void)
{
    assert(usb && pages_read == 3 && !ranks);
    panel = true;
}

void enable_startup_output(void)
{
    assert(panel && !ranks);
    output_enabled = true;
}

void seed_ui_random(uint8_t seed)
{
    assert(!seeded && !irq_mask && !draws && panel);
    first_seed = seed;
    seeded = true;
}

uint32_t ui_random(void)
{
    assert(seeded);
    if (draws++)
    {
        assert(presented && now - overlay_ms == 2000U);
    }
    return first_seed;
}

void lcd_draw_splash(const wm_splash_asset_t *images, size_t count)
{
    assert(images == wm_splash_images && count == 5 && !presented);
    assert(!draws && seeded);
    ui_random();
    advance(69);  /* Acquisition continues through the simulated SPI transfer. */
    overlay_ms = now;
}

void finish_splash(void)
{
    assert(draws == 1 && now == overlay_ms);
    presented = true;
}

static uint8_t *page(uint32_t address)
{
    assert(address == WM_SETTINGS_MAIN_ADDRESS || address == WM_SETTINGS_BACKUP_ADDRESS);
    return pages[address == WM_SETTINGS_BACKUP_ADDRESS];
}

const uint8_t *wm_settings_factory_record(void)
{
    return NULL;
}

const uint8_t *wm_settings_flash_page(uint32_t address)
{
    pages_read |= address == WM_SETTINGS_MAIN_ADDRESS ? 1U : 2U;
    return page(address);
}

bool wm_settings_flash_erase(uint32_t address)
{
    assert(!ranks && !panel_busy && !irq_mask);
    ++writes;
    flash_delay += 37;
    memset(page(address), 0xff, WM_SETTINGS_PAGE_SIZE);
    return true;
}

bool wm_settings_flash_write(uint32_t address, const uint8_t *data)
{
    wm_settings_flash_erase(address);
    if (fail_write)
    {
        return false;
    }
    memcpy(page(address), data, WM_SETTINGS_PAGE_SIZE);
    return true;
}
