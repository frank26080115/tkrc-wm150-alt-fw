/* Foreground WM150 startup and requests, with one interrupt writer for the
 * meter. SysTick runs above DMA. DMA masks interrupts through publication. */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "runtime.h"

#include "cli.h"
#include "fast_stream.h"
#include "lcd.h"
#include "middle/adc.h"
#include "middle/io_utils.h"
#include "screen.h"
#include "stream.h"
#include "sys_utils.h"
#include "wm_hardware.h"

#define SPLASH_MS       2000U
#define ADC_STALL_MS       3U  /* Longest DMA half is 1.5 ms at 10 kHz. */
#define ADC_RETRY_MS      10U

typedef enum { WAIT_SEED, SHOW_SPLASH, METER, DRAW_FAST, ENTER_FAST, STREAMING } phase_t;
typedef enum { STOPPED, STARTING, ARMED, RUNNING, FAILED } acquisition_t;
typedef enum { IDLE, CAPTURE, DRAIN_LCD, WAIT_STOP, WAIT_RESTART, COMPLETE } job_t;

// -----------------------------------------------------------------------------
// State and function prototypes
// -----------------------------------------------------------------------------

typedef struct
{
    phase_t phase;
    volatile wm_stream_t stream;
    volatile acquisition_t adc;
    volatile bool fast_table, stop_requested, seeded, discard_fast_block;
    volatile uint32_t progress_ms, faults;
    uint32_t origin_ms, splash_ms, fast_hz;
    uint8_t seed;
    bool large, meter_drawn;
    job_t job;
    wm_save_action_t action;
    wm_completion_t result;
} runtime_state_t;

static runtime_state_t app;
static wm_session_t session;
static wm_model_t model;
static wm_fast_stream_t pairs;

static bool present_splash(void);
static void service_fast(void);
static void service_save(void);
static void finish_capture(void);
static void request_stop(void);
static void start_table(bool fast);
static void retry_table(void);
static bool editable(void);
static void publish_curves(void);
static uint32_t lock(void);

// -----------------------------------------------------------------------------
// Boot and foreground dispatch
// -----------------------------------------------------------------------------

void runtime_boot(void)
{
    /* Only called at reset. PA8 is an input and TIMER0 is stopped. */
    app = (runtime_state_t){0};
    cli_init();
    wm_session_boot(&session);
    sync_tick_ms();
    lcd_init();
    enable_startup_output();
    wm_fast_init(&pairs);
    wm_model_init(&model, &session.curves, get_tick_ms());
    start_table(false);
}

void runtime_poll(void)
{
    if (app.stream == WM_FAST)
    {
        service_fast();
        return;
    }

    if (app.job == DRAIN_LCD || app.job == WAIT_STOP || app.job == WAIT_RESTART)
    {
        service_save();
        return;
    }
    retry_table();
    if (app.phase != METER && !present_splash())
    {
        return;
    }

    /* Accept commands only after presentation. A command can change the
     * mode immediately. Never dispatch another meter task after that. */
    cli_process();
    if (app.stream == WM_FAST || app.job == DRAIN_LCD)
    {
        return;
    }
    if (app.job == CAPTURE)
    {
        finish_capture();
    }
    screen_meter(!app.meter_drawn);
    app.meter_drawn = true;
}

static bool present_splash(void)
{
    if (app.phase == WAIT_SEED)
    {
        uint32_t mask = lock();
        bool ready = app.seeded || app.faults;
        uint8_t seed = app.seed;
        __set_PRIMASK(mask);
        if (!ready)
        {
            return false;
        }

        /* If the ADC never starts, use zero so the fault display and
         * console remain reachable. A later recovery never redraws it. */
        seed_ui_random(seed);
        lcd_draw_splash(wm_splash_images, wm_splash_count);
        finish_splash();
        app.splash_ms = get_tick_ms();
        app.phase = SHOW_SPLASH;
    }
    if (get_tick_ms() - app.splash_ms < SPLASH_MS)
    {
        return false;
    }

    uint32_t mask = lock();
    uint16_t knob = model.latest.raw_knob;
    __set_PRIMASK(mask);
    uint8_t policy = session.working.font_policy;
    app.large = policy == WM_FONT_LARGE || (policy == WM_FONT_KNOB && knob >= 2048U) ||
                (policy == WM_FONT_RANDOM && (ui_random() & 1U));
    app.phase = METER;
    return true;
}

static void service_fast(void)
{
    if (app.phase == DRAW_FAST && screen_idle())
    {
        screen_fast();
        app.phase = ENTER_FAST;
    }
    if (app.phase == ENTER_FAST && screen_idle())
    {
        request_stop();
        if (app.adc == STOPPED)
        {
            app.phase = STREAMING;
            start_table(true);
        }
    }
    if (app.phase == STREAMING)
    {
        retry_table();
    }
    /* Service USB even while the static screen drains or the ADC retries. */
    stream_fast_poll();
}

// -----------------------------------------------------------------------------
// Acquisition and supervision
// -----------------------------------------------------------------------------

void runtime_scan_isr(const uint16_t *scan, unsigned count)
{
    if (app.adc == STOPPED || app.adc == FAILED)
    {
        return;
    }
    uint32_t now = get_tick_ms();
    if (count != (app.fast_table ? WM_FAST_DMA_WORDS : WM_RANK_COUNT))
    {
        runtime_adc_fault_isr();
        return;
    }
    if (app.fast_table)
    {
        if (app.discard_fast_block)
        {
            app.discard_fast_block = false;
            pairs.total += WM_FAST_BATCH_PAIRS;
            pairs.discarded += WM_FAST_BATCH_PAIRS;
        }
        else
        {
            wm_fast_push(&pairs, scan, WM_FAST_BATCH_PAIRS);
        }
    }
    else if (app.stream != WM_FAST)
    {
        if (!app.seeded)
        {
            model.history_ms = now;
        }
        else if (app.adc != RUNNING)
        {
            /* Include calibration and waiting for the first complete scan
             * in the interruption. Never backfill charge across this gap. */
            wm_model_gap(&model, now);
        }
        if (!wm_model_scan(&model, scan, now))
        {
            runtime_adc_fault_isr();
            return;
        }
        if (!app.seeded)
        {
            for (unsigned i = 0; i < WM_RANK_COUNT; ++i)
            {
                app.seed |= (scan[i] & 1U) << i;
            }
            app.origin_ms = now;
            app.seeded = true;
        }
        wm_capture_sample(&session, scan);
        ppm_sample(wm_filtered_q4(&model.latest, WM_RANK_KNOB));
    }

    app.progress_ms = now;
    if (app.stop_requested)
    {
        adc_stop();
        app.stop_requested = false;
        app.adc = STOPPED;
    }
    else
    {
        app.adc = RUNNING;
    }
}

void runtime_tick_isr(uint32_t now_ms)
{
    /* Progress means a new completion even if every ADC code is constant.
     * STOPPED covers deliberate pauses. STARTING has its own bounded waits. */
    if ((app.adc == ARMED || app.adc == RUNNING) && now_ms - app.progress_ms >= ADC_STALL_MS)
    {
        runtime_adc_fault_isr();
    }
}

void runtime_adc_fault_isr(void)
{
    adc_stop();
    app.adc = FAILED;
    app.stop_requested = false;
    app.progress_ms = get_tick_ms();
    ++app.faults;
    if (app.stream != WM_FAST)
    {
        ppm_fault();
        if (session.capture.state != WM_CAPTURE_IDLE)
        {
            session.capture.state = WM_CAPTURE_FAILED;
        }
        if (app.seeded)
        {
            wm_model_gap(&model, app.progress_ms);
        }
    }
}

static void request_stop(void)
{
    uint32_t mask = lock();
    if (app.adc == FAILED)
    {
        app.adc = STOPPED;  /* Fault handling already shut down DMA. */
    }
    else if (app.adc != STOPPED)
    {
        app.stop_requested = true;
    }
    __set_PRIMASK(mask);
}

static void start_table(bool fast)
{
    if (!fast && app.seeded)
    {
        ppm_scan_gap();
        /* Fill long gaps here while DMA is stopped. The first completion
         * only needs to cover the few milliseconds of ADC setup. */
        wm_model_gap(&model, get_tick_ms());
    }
    app.fast_table = fast;
    app.discard_fast_block = false;
    app.adc = STARTING;
    bool armed = adc_start(fast ? app.fast_hz : 0U);
    uint32_t mask = lock();
    /* An early completion or DMA error can precede adc_start's return. */
    if (app.adc == STARTING)
    {
        if (armed)
        {
            app.progress_ms = get_tick_ms();
            app.adc = ARMED;
        }
        else
        {
            runtime_adc_fault_isr();
        }
    }
    __set_PRIMASK(mask);
}

static void retry_table(void)
{
    if (app.adc == FAILED && get_tick_ms() - app.progress_ms >= ADC_RETRY_MS)
    {
        start_table(app.fast_table);
    }
}

// -----------------------------------------------------------------------------
// Snapshots and foreground consumers
// -----------------------------------------------------------------------------

void runtime_snapshot(wm_runtime_snapshot_t *out)
{
    uint32_t mask = lock();
    wm_model_snapshot(&model, &out->meter);
    out->pwm = ppm_status();
    out->now_ms = get_tick_ms();
    out->elapsed_ms = app.seeded ? out->now_ms - app.origin_ms : 0;
    out->adc_faults = app.faults;
    out->ranks = (app.adc == ARMED || app.adc == RUNNING) ?
                 (app.fast_table ? 2U : WM_RANK_COUNT) : 0U;
    out->fresh_mask = 0;
    if (app.adc == RUNNING)
    {
        if (app.fast_table)
        {
            out->fresh_mask = (1U << WM_RANK_VOLTAGE) | (1U << WM_RANK_CURRENT);
        }
        else if (app.stream != WM_FAST)
        {
            out->fresh_mask = (1U << WM_RANK_COUNT) - 1U;
        }
    }
    /* Filtered readings belong exclusively to the full table. */
    out->meter.fresh = out->fresh_mask != 0 && !app.fast_table;
    out->pairs = pairs.total;
    out->dropped = pairs.dropped;
    out->discarded = pairs.discarded;
    __set_PRIMASK(mask);

    out->stream = app.stream;
    out->large = app.large;
    out->ready = app.phase >= METER;
    out->busy = app.job != IDLE;
}

void runtime_session(wm_session_t *out)
{
    uint32_t mask = lock();
    *out = session;
    __set_PRIMASK(mask);
}

bool runtime_history(const wm_history_cursor_t *cursor, unsigned age,
                     uint16_t pair_q4[WM_CHANNEL_COUNT])
{
    /* Validate the whole prepared frame with wm_history_intact before use. */
    return wm_history_read(&model, cursor, age, pair_q4);
}

wm_stream_t runtime_stream(void)
{
    return app.stream;
}

bool runtime_start_stream(wm_stream_t stream, uint32_t fast_hz)
{
    if (app.phase != METER || app.job != IDLE)
    {
        return false;
    }
    if (stream == WM_FAST)
    {
        /* Only a bare command can use the experimental 200 kHz default.
         * All selectable rates divide TIMER2 into even periods exactly. */
        if (!fast_hz)
        {
            fast_hz = WM_FAST_DEFAULT_HZ;
        }
        else if (fast_hz != 10000U && fast_hz != 20000U && fast_hz != 25000U &&
                 fast_hz != 40000U && fast_hz != 50000U && fast_hz != 100000U)
        {
            return false;
        }
    }
    else if (fast_hz || (stream != WM_LOG_CSV && stream != WM_ADC_CSV))
    {
        return false;
    }
    uint32_t mask = lock();
    /* A reset or close can interrupt parsing. Check at the same boundary
     * that latches the one-way switch, before discarding the old mode. */
    if (cli_session_changed())
    {
        __set_PRIMASK(mask);
        return false;
    }
    if (stream == WM_LOG_CSV)
    {
        wm_log_start(&model);
    }
    else
    {
        wm_log_stop(&model);
    }
    app.stream = stream;
    if (stream == WM_FAST)
    {
        /* Freeze PB0 and all meter work now, even if the LCD is still busy. */
        app.fast_hz = fast_hz;
        app.phase = DRAW_FAST;
    }
    __set_PRIMASK(mask);
    return true;
}

uint32_t runtime_fast_hz(void)
{
    return app.fast_hz;
}

bool runtime_stop_stream(wm_stream_t stream)
{
    if ((stream != WM_LOG_CSV && stream != WM_ADC_CSV) || app.stream != stream)
    {
        return false;
    }
    uint32_t mask = lock();
    wm_log_stop(&model);
    app.stream = WM_INTERACTIVE;
    __set_PRIMASK(mask);
    return true;
}

void runtime_session_lost(void)
{
    if (app.stream == WM_FAST)
    {
        /* The half currently filling can contain samples from both sessions. */
        uint32_t mask = lock();
        wm_fast_discard(&pairs);
        app.discard_fast_block = app.fast_table && (app.adc == RUNNING || app.adc == ARMED);
        __set_PRIMASK(mask);
        return;
    }
    runtime_stop_stream(app.stream);
    if (app.job == CAPTURE)
    {
        uint32_t mask = lock();
        wm_capture_abort(&session);
        __set_PRIMASK(mask);
        app.result = (wm_completion_t){.capture = true};
        app.job = COMPLETE;
    }
}

bool runtime_log_close(wm_log_window_t *window)
{
    uint32_t mask = lock();
    bool valid = wm_log_close(&model, get_tick_ms(), ppm_status().width_us, window);
    __set_PRIMASK(mask);
    return valid;
}

unsigned runtime_fast_available(void)
{
    return wm_fast_available(&pairs);
}

size_t runtime_fast_read(uint8_t *out, size_t capacity)
{
    return wm_fast_read(&pairs, out, capacity);
}

// -----------------------------------------------------------------------------
// Foreground edits and asynchronous completion
// -----------------------------------------------------------------------------

bool runtime_set_pwm(int32_t width_us)
{
    /* Switch sources and update the shadow compare atomically with respect
     * to the next scan, ADC shutdown and USB session changes. */
    uint32_t mask = lock();
    bool ok = app.phase == METER && app.stream == WM_INTERACTIVE && app.job == IDLE &&
              app.adc == RUNNING && !cli_session_changed() &&
              ppm_override(width_us, wm_filtered_q4(&model.latest, WM_RANK_KNOB));
    __set_PRIMASK(mask);
    return ok;
}

bool runtime_capture(wm_channel_t channel, wm_point_t point, uint32_t value)
{
    if (!editable())
    {
        return false;
    }
    uint32_t mask = lock();
    bool ok = app.adc == RUNNING && wm_capture_start(&session, channel, point, value);
    __set_PRIMASK(mask);
    if (ok)
    {
        app.job = CAPTURE;
    }
    return ok;
}

bool runtime_slow_sample(void)
{
    if (app.phase != METER || app.stream != WM_INTERACTIVE || app.job != IDLE)
    {
        return false;
    }
    uint32_t mask = lock();
    bool ok = app.adc == RUNNING && wm_slow_sample_start(&session);
    __set_PRIMASK(mask);
    if (ok)
    {
        app.job = CAPTURE;
    }
    return ok;
}

static void finish_capture(void)
{
    /* The DMA writer freezes the completed sample set. Validate a private
     * copy with interrupts enabled. A fault can still veto publication. */
    uint32_t mask = lock();
    if (session.capture.state == WM_CAPTURE_RUNNING)
    {
        __set_PRIMASK(mask);
        return;
    }
    wm_session_t candidate = session;
    __set_PRIMASK(mask);

    bool valid = wm_capture_finish(&candidate);
    mask = lock();
    /* A USB reset or close can arrive during foreground curve validation. */
    valid = valid && session.capture.state == WM_CAPTURE_READY && !cli_session_changed();
    if (valid && !candidate.capture.paired)
    {
        session.working = candidate.working;
        session.curves = candidate.curves;
        wm_model_apply(&model, &session.curves);
    }
    wm_capture_abort(&session);
    __set_PRIMASK(mask);
    app.result = (wm_completion_t){.capture = true, .ok = valid};
    app.job = COMPLETE;
}

bool runtime_save(wm_save_action_t action)
{
    if (!editable() || (unsigned)action > WM_DESTROY_SETTINGS)
    {
        return false;
    }
    app.job = DRAIN_LCD;
    app.action = action;
    return true;
}

static void service_save(void)
{
    if (app.job == DRAIN_LCD)
    {
        if (!screen_idle())
        {
            return;
        }
        app.job = WAIT_STOP;
        request_stop();
    }
    if (app.job == WAIT_STOP)
    {
        if (app.adc != STOPPED && app.adc != FAILED)
        {
            return;
        }
        /* No pending DMA or LCD access. TIMER0 continues in hardware.
         * TIMER1 advances even when flash stalls instruction fetch. */
        app.result = (wm_completion_t){.storage = wm_session_write(&session, app.action)};
        sync_tick_ms();
        app.job = WAIT_RESTART;
        start_table(false);
    }
    acquisition_t state = app.adc;
    if (state == RUNNING || state == FAILED)
    {
        app.result.restarted = state == RUNNING;
        app.result.ok = app.result.restarted && app.result.storage == WM_STORE_OK;
        app.job = COMPLETE;
    }
}

bool runtime_take_completion(wm_completion_t *result)
{
    if (app.job != COMPLETE)
    {
        return false;
    }
    *result = app.result;
    app.job = IDLE;
    return true;
}

bool runtime_set_reference(wm_channel_t channel, wm_point_t point, wm_reference_t reference)
{
    if (!editable() || !wm_session_set_reference(&session, channel, point, reference))
    {
        return false;
    }
    publish_curves();
    return true;
}

bool runtime_clear(wm_channel_t channel, wm_point_t point)
{
    if (!editable() || !wm_session_clear(&session, channel, point))
    {
        return false;
    }
    publish_curves();
    return true;
}

bool runtime_cancel(void)
{
    if (!editable() || !wm_session_cancel(&session))
    {
        return false;
    }
    publish_curves();
    return true;
}

bool runtime_layout(wm_font_policy_t policy)
{
    if (!editable() || !wm_session_stage_layout(&session, policy))
    {
        return false;
    }
    if (policy == WM_FONT_SMALL || policy == WM_FONT_LARGE)
    {
        app.large = policy == WM_FONT_LARGE;
    }
    return true;
}

// -----------------------------------------------------------------------------
// Short exchanges with the DMA writer
// -----------------------------------------------------------------------------

static bool editable(void)
{
    return app.phase == METER && app.stream == WM_INTERACTIVE &&
           app.job == IDLE && !session.store.destroyed;
}

static void publish_curves(void)
{
    uint32_t mask = lock();
    wm_model_apply(&model, &session.curves);
    __set_PRIMASK(mask);
}

static uint32_t lock(void)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    return mask;
}
