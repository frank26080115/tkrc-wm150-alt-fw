/*
 * This file coordinates the meter from the first splash screen through normal operation and PC
 * streaming. The main loop handles work such as drawing, processing commands and saving
 * settings. An interrupt runs when new ADC readings arrive, so measuring can continue while
 * the main loop is busy. SysTick has higher priority than the ADC data transfer interrupt,
 * which briefly masks interrupts while making a complete update visible to readers.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "runtime.h"

#include "usb_cli/cli.h"
#include "usb_cli/fast_stream.h"
#include "screen/lcd.h"
#include "middle/adc.h"
#include "middle/io_utils.h"
#include "screen/screen.h"
#include "usb_cli/stream.h"
#include "sys_utils.h"
#include "wm_hardware.h"

#define SPLASH_MS    2000U
#define ADC_STALL_MS 3U /* Longest DMA half is 1.5 ms at 10 kHz. */
#define ADC_RETRY_MS 10U

/* Three things can be at different stages at once. For example, while a
 * save waits for the LCD, the screen is still in METER, the ADC can still
 * be RUNNING and the command is already in DRAIN_LCD. */
typedef enum
{
    WAIT_SEED,
    SHOW_SPLASH,
    METER,
    DRAW_FAST,  /* Finish the current LCD transfer, then draw PC STREAM MODE. */
    ENTER_FAST, /* Finish drawing that message before switching the ADC. */
    STREAMING
} phase_t;

typedef enum
{
    STOPPED,
    STARTING, /* Inside adc_start(). An interrupt can already arrive here. */
    ARMED,    /* Setup succeeded. Still waiting for the first complete block. */
    RUNNING,  /* At least one block has arrived since the last start. */
    FAILED
} acquisition_t;

/* One CLI command can take many passes through runtime_poll(). The job
 * records where to continue. Most passes see IDLE and skip all of this. */
typedef enum
{
    IDLE,
    CAPTURE,      /* Collect readings for slow_sample or calibration. */
    DRAIN_LCD,    /* Let the LCD finish sending the row already in progress. */
    WAIT_STOP,    /* Wait for the ADC to stop, then write or erase settings. */
    WAIT_RESTART, /* Check that normal ADC scans have resumed. */
    COMPLETE      /* Keep the result until the console collects it. */
} job_t;

// -----------------------------------------------------------------------------
// State and function prototypes
// -----------------------------------------------------------------------------

typedef struct
{
    phase_t                phase;
    volatile wm_stream_t   stream;
    volatile acquisition_t adc;
    volatile bool          fast_table, stop_requested, seeded, discard_fast_block;
    volatile uint32_t      progress_ms, faults;
    uint32_t               origin_ms, splash_ms, fast_hz;
    uint8_t                seed;
    bool                   large, meter_drawn;
    job_t                  job;
    wm_save_action_t       action;
    wm_completion_t        result;
} runtime_state_t;

static runtime_state_t app;
/* A live zero, A or B command measures the same input three ways. The
 * normal scan and the two fast rates can give different ADC counts even
 * with a steady input. The PC uses the two fast measurements to estimate
 * the count at intermediate rates. We stay in the CLI throughout. */
static struct
{
    bool          active, abandoned;    /* A lost terminal can leave ADC cleanup to finish. */
    wm_cal_mode_t mode;                 /* Which measurement is in progress or just stopped. */
    uint32_t      skip, remaining, sum; /* Samples to ignore, samples still needed, raw total. */
} cal;

static wm_session_t     session;
static wm_model_t       model;
static wm_fast_stream_t pairs;

static bool     present_splash(void);
static void     service_fast(void);
static void     service_save(void);
static void     finish_capture(void);
static void     sample_fast_calibration(const uint16_t* scan);
static bool     advance_calibration(void);
static uint32_t calibration_hz(void);
static void     end_capture(void);
static void     request_stop(void);
static void     start_table(uint32_t hz);
static void     retry_table(void);
static bool     editable(void);
static void     publish_curves(void);
static uint32_t lock(void);

// -----------------------------------------------------------------------------
// Boot and foreground dispatch
// -----------------------------------------------------------------------------

void runtime_boot(void)
{
    /* Only called at reset. PA8 is an input and TIMER0 is stopped. */
    app        = (runtime_state_t){0};
    cal.active = false;
    cli_init();
    wm_session_boot(&session);
    sync_tick_ms();
    lcd_init();
    enable_startup_output();
    wm_fast_init(&pairs);
    wm_model_init(&model, &session.curves, get_tick_ms());
    start_table(0);
}

void runtime_poll(void)
{
    /* start_fast gives the USB port to the binary stream until reset.
     * service_fast() draws the static message once. Returning here also
     * prevents incoming bytes from being interpreted as CLI commands. */
    if (app.stream == WM_FAST)
    {
        service_fast();
        return;
    }

    /* Only layout_save, calib_save or calib_destroy can start this sequence.
     * Finish the LCD transfer, pause the ADC for the flash operation, then
     * wait for scans to resume. Each pass picks up where the last one left
     * off. Return here to keep new commands and redraws out of the way. */
    if (app.job == DRAIN_LCD || app.job == WAIT_STOP || app.job == WAIT_RESTART)
    {
        service_save();
        return;
    }

    /* A full calibration switches ADC modes itself. It must see any
     * failure before the normal recovery code tries to restart the ADC. */
    if (!cal.active)
    {
        retry_table();
    }

    /* present_splash() returns false while waiting for the first scan
     * or the end of the two-second splash. Sampling continues meanwhile. */
    if (app.phase != METER && !present_splash())
    {
        return;
    }

    /* A command accepted on this pass can require an idle LCD. Check
     * again before screen_meter() has a chance to start another row. */
    cli_process();
    if (app.stream == WM_FAST || app.job == DRAIN_LCD)
    {
        return;
    }
    if (app.job == CAPTURE)
    {
        finish_capture();
        /* Only a full calibration borrows the ADC for fast scans.
         * slow_sample and zero shifts can keep the live display running. */
        if (cal.active)
        {
            return;
        }
    }
    screen_meter(!app.meter_drawn);
    app.meter_drawn = true;
}

static bool present_splash(void)
{
    if (app.phase == WAIT_SEED)
    {
        uint32_t mask  = lock();
        bool     ready = app.seeded || app.faults;
        uint8_t  seed  = app.seed;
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
        app.phase     = SHOW_SPLASH;
    }
    if (get_tick_ms() - app.splash_ms < SPLASH_MS)
    {
        return false;
    }

    uint32_t mask = lock();
    uint16_t knob = model.latest.raw_knob;
    __set_PRIMASK(mask);
    /* Decide once, after the knob voltage has had the splash interval
     * to settle. Turning the knob later should only affect the servo. */
    uint8_t policy = session.working.font_policy;
    app.large      = policy == WM_FONT_LARGE || (policy == WM_FONT_KNOB && knob >= 2048U) ||
                     (policy == WM_FONT_RANDOM && (ui_random() & 1U));
    app.phase      = METER;
    return true;
}

static void service_fast(void)
{
    /* start_fast has already stopped command processing, but the ADC is
     * still scanning all five inputs. The same screen_idle() call has
     * two jobs here, depending on which picture is being sent.
     *
     * DRAW_FAST   Finish the current meter row and drop any unsent rows.
     * ENTER_FAST Send the queued PC STREAM MODE picture one row at a time.
     * STREAMING  The LCD is quiet and the ADC can run at the requested rate. */
    if (app.phase == DRAW_FAST && screen_idle())
    {
        screen_fast();
        app.phase = ENTER_FAST;
    }
    if (app.phase == ENTER_FAST && screen_idle())
    {
        /* Usually the first request just sets a flag. The ADC interrupt
         * stops at a complete scan, so another pass can safely switch modes. */
        request_stop();
        if (app.adc == STOPPED)
        {
            app.phase = STREAMING;
            start_table(app.fast_hz);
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

void runtime_scan_isr(const uint16_t* scan, unsigned count)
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
    /* fast_table describes the samples in memory. WM_FAST describes
     * what the user requested. Calibration also uses the fast table,
     * but those samples belong to the calibration average alone. */
    if (app.fast_table)
    {
        if (cal.active)
        {
            sample_fast_calibration(scan);
        }
        else if (app.discard_fast_block)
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
    /* After start_fast, normal scans can still arrive while the LCD
     * finishes. Ignore them so the last servo pulse width stays fixed. */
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
            app.seeded    = true;
        }
        if (cal.active && cal.skip)
        {
            --cal.skip;
        }
        else
        {
            wm_capture_sample(&session, scan);
            /* READY stays set through the fast measurements and the return
             * to normal scans. Only stop here on the initial meter pass.
             * Stopping again on the first restored scan would prevent the
             * main loop from ever seeing the ADC running again. */
            if (cal.active && cal.mode == WM_CAL_METER && session.capture.state == WM_CAPTURE_READY)
            {
                app.stop_requested = true;
            }
        }
        ppm_sample(wm_filtered_q4(&model.latest, WM_RANK_KNOB));
    }

    /* A stop request takes effect here, after the last complete block.
     * The main loop can then change ADC settings or work on flash. */
    app.progress_ms = now;
    if (app.stop_requested)
    {
        adc_stop();
        app.stop_requested = false;
        app.adc            = STOPPED;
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
    app.adc            = FAILED;
    app.stop_requested = false;
    app.progress_ms    = get_tick_ms();
    ++app.faults;
    /* In PC stream mode the timer deliberately holds a fixed pulse.
     * In meter mode a lost scan could leave the servo following a stale
     * knob position. Latch PWM off even if sampling recovers later. */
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
        app.adc = STOPPED; /* Fault handling already shut down DMA. */
    }
    else if (app.adc != STOPPED)
    {
        app.stop_requested = true;
    }
    __set_PRIMASK(mask);
}

/* A "table" is the list of ADC inputs to read, in order. Zero selects
 * the normal five inputs. A rate in Hz selects voltage/current pairs. */
static void start_table(uint32_t hz)
{
    bool fast = hz != 0;
    if (!fast && app.seeded)
    {
        ppm_scan_gap();
        /* Fill long gaps here while DMA is stopped. The first completion
         * only needs to cover the few milliseconds of ADC setup. */
        wm_model_gap(&model, get_tick_ms());
    }
    app.fast_table         = fast;
    app.discard_fast_block = false;
    app.adc                = STARTING;
    bool     armed         = adc_start(hz);
    uint32_t mask          = lock();
    /* An early completion or DMA error can precede adc_start's return. */
    if (app.adc == STARTING)
    {
        if (armed)
        {
            app.progress_ms = get_tick_ms();
            app.adc         = ARMED;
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
        start_table(app.fast_table ? app.fast_hz : 0U);
    }
}

// -----------------------------------------------------------------------------
// Snapshots and foreground consumers
// -----------------------------------------------------------------------------

void runtime_snapshot(wm_runtime_snapshot_t* out)
{
    uint32_t mask = lock();
    wm_model_snapshot(&model, &out->meter);
    out->pwm        = ppm_status();
    out->now_ms     = get_tick_ms();
    out->elapsed_ms = app.seeded ? out->now_ms - app.origin_ms : 0;
    out->adc_faults = app.faults;
    out->ranks      = (app.adc == ARMED || app.adc == RUNNING) ? (app.fast_table ? 2U : WM_RANK_COUNT) : 0U;
    /* A snapshot keeps the last numbers across a pause. Each set bit
     * tells the reader which input is actually being sampled now. */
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
    out->pairs       = pairs.total;
    out->dropped     = pairs.dropped;
    out->discarded   = pairs.discarded;
    __set_PRIMASK(mask);

    out->stream = app.stream;
    out->large  = app.large;
    out->ready  = app.phase >= METER;
    out->busy   = app.job != IDLE;
}

void runtime_session(wm_session_t* out)
{
    uint32_t mask = lock();
    *out          = session;
    __set_PRIMASK(mask);
}

bool runtime_history(const wm_history_cursor_t* cursor, unsigned age, uint16_t pair_q4[WM_CHANNEL_COUNT])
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
        else if (fast_hz != 10000U && fast_hz != 20000U && fast_hz != 25000U && fast_hz != 40000U &&
                 fast_hz != 50000U && fast_hz != 100000U)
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
    /* start_log needs every normal scan since the last CSV row. start_adc
     * only takes a snapshot and start_fast has its own queue. Switching
     * streams discards the unfinished average from the previous command. */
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
        app.phase   = DRAW_FAST;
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
        /* Throw away both the queued pairs and, if DMA is running, the
         * next block it delivers. That block may already contain samples
         * from before the PC reconnected. Keep streaming at the same rate. */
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
        /* A disconnect during the first meter pass can simply cancel.
         * Once that scan has stopped we also owe the meter a restart.
         * Mark the point as failed and let advance_calibration() restore
         * normal scans before releasing PWM. No new terminal gets a reply. */
        if (cal.active && (app.fast_table || app.adc == STOPPED || cal.mode == WM_CAL_COUNT))
        {
            cal.abandoned         = true;
            session.capture.state = WM_CAPTURE_FAILED;
            if (app.fast_table)
            {
                adc_stop();
                app.adc = STOPPED;
            }
            __set_PRIMASK(mask);
            return;
        }
        end_capture();
        __set_PRIMASK(mask);
        app.result = (wm_completion_t){.capture = true};
        app.job    = COMPLETE;
    }
}

bool runtime_log_close(wm_log_window_t* window)
{
    uint32_t mask  = lock();
    bool     valid = wm_log_close(&model, get_tick_ms(), ppm_status().width_us, window);
    __set_PRIMASK(mask);
    return valid;
}

unsigned runtime_fast_available(void)
{
    return wm_fast_available(&pairs);
}

size_t runtime_fast_read(uint8_t* out, size_t capacity)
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
    bool     ok   = app.phase == METER && app.stream == WM_INTERACTIVE && app.job == IDLE && app.adc == RUNNING &&
                    !cli_session_changed() && ppm_override(width_us, wm_filtered_q4(&model.latest, WM_RANK_KNOB));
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
    bool     ok   = app.adc == RUNNING && wm_capture_start(&session, channel, point, value);
    /* A zero shift moves only the meter curve. An ordinary point also
     * needs the same reference measured at both fast rates, so keep the
     * servo quiet until we are back to reading the knob. */
    if (ok && point != WM_POINT_ZERO_SHIFT)
    {
        /* The five-channel scan is already running. Start there and let
         * runtime_scan_isr() request a stop once the meter average is ready. */
        ppm_pause();
        cal.active    = true;
        cal.abandoned = false;
        cal.mode      = WM_CAL_METER;
        /* Let an in-flight servo pulse finish before taking any samples. */
        cal.skip = 32U; /* At least 3 ms, even with a pending scan. */
    }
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
    bool     ok   = app.adc == RUNNING && wm_slow_sample_start(&session);
    __set_PRIMASK(mask);
    if (ok)
    {
        app.job = CAPTURE;
    }
    return ok;
}

_Static_assert((WM_CAL_HIGH_HZ / 10U) <= UINT32_MAX / (WM_ADC_Q4_MAX + 1U),
               "Fast calibration sum must fit, including Q4 rounding");

/* Discard 10 ms after each table change, then integrate exactly 100 ms
 * of the requested channel. Both ADC layouts deliver [V,I] pairs. */
static void sample_fast_calibration(const uint16_t* scan)
{
    /* DMA gives us V0, I0, V1, I1 and so on. Start at 0 for voltage
     * or 1 for current and count one reading per pair for this point. */
    unsigned offset = session.capture.channel == WM_CURRENT;
    for (unsigned i = offset; i < WM_FAST_DMA_WORDS; i += 2)
    {
        if (cal.skip)
        {
            --cal.skip;
            continue;
        }
        if (scan[i] >= WM_ADC_FULL_SCALE)
        {
            session.capture.state = WM_CAPTURE_FAILED;
            app.stop_requested    = true;
            return;
        }
        cal.sum += scan[i];
        /* The last sample can fall in the middle of a DMA block. Stop
         * adding here so the divisor in advance_calibration() stays exact.
         * runtime_scan_isr() stops the hardware after we return. */
        if (!--cal.remaining)
        {
            app.stop_requested = true;
            return;
        }
    }
}

static uint32_t calibration_hz(void)
{
    return cal.mode == WM_CAL_LOW ? WM_CAL_LOW_HZ : WM_CAL_HIGH_HZ;
}

/* finish_capture() calls this on successive main-loop passes for a live
 * zero, A or B calibration. The interrupt collects samples between calls.
 * Return false while more work is pending. True means the caller can now
 * check the result, which may still be a failure. */
static bool advance_calibration(void)
{
    acquisition_t state = app.adc;
    if (cal.mode == WM_CAL_COUNT)
    {
        /* The last call requested normal scans again. Wait for the first
         * complete scan or a fault before finishing the command. */
        return state == RUNNING || state == FAILED;
    }
    if (cal.mode == WM_CAL_METER && state != STOPPED && session.capture.state == WM_CAPTURE_FAILED)
    {
        return true; /* No table change on a clipped normal scan. */
    }
    /* READY describes the original meter readings and stays set while
     * fast samples accumulate. Wait for the ADC to stop before using sum. */
    if (state != STOPPED && state != FAILED)
    {
        return false;
    }
    /* For example, keep the load at 5 A for all three passes of a 5 A
     * calibration. LOW and HIGH refer to sample rates. On entry cal.mode
     * tells us which pass just finished, starting with the meter pass
     * selected by runtime_capture(). Each row is a separate visit here.
     *
     * WM_CAL_METER   Meter samples are in capture.raw. Start 10 kHz.
     * WM_CAL_LOW     Store the 10 kHz mean in fast_q4[0]. Start 100 kHz.
     * WM_CAL_HIGH    Store the 100 kHz mean in fast_q4[1]. Restore the meter.
     *
     * WM_CAL_COUNT is the waiting state above and never reaches this block. */
    if (session.capture.state == WM_CAPTURE_READY)
    {
        if (cal.mode != WM_CAL_METER)
        {
            /* Each fast pass measures for 0.1 s, giving 1,000 or 10,000
             * readings. Multiply by 16 before dividing to keep sixteenths
             * of an ADC count. Adding n/2 rounds to the nearest sixteenth. */
            uint32_t n                                     = calibration_hz() / 10U;
            session.capture.fast_q4[cal.mode - WM_CAL_LOW] = (cal.sum * 16U + n / 2U) / n;
        }
        /* ++cal.mode selects the next pass. At LOW or HIGH we give the
         * ADC 10 ms to settle and collect 100 ms of readings. For example,
         * at 10 kHz we skip 100 and then add up 1,000. Incrementing HIGH
         * gives COUNT, so we skip this branch and restore the meter. */
        if (++cal.mode < WM_CAL_COUNT)
        {
            uint32_t hz   = calibration_hz();
            cal.skip      = hz / 100U;
            cal.remaining = hz / 10U;
            cal.sum       = 0;
            start_table(hz);
            return false;
        }
        /* Both slots are now filled. The caller can use them together
         * only if the normal scan also restarts successfully. */
        session.capture.has_fast = true;
    }
    /* A failed reading skips any remaining rates. Both paths still
     * need the normal five inputs, including the knob. Zero selects that
     * scan and clearing skip lets the first reading through immediately. */
    cal.mode = WM_CAL_COUNT;
    cal.skip = 0;
    start_table(0);
    return false;
}

static void end_capture(void)
{
    /* This also runs on success. wm_capture_abort() returns the collector
     * to IDLE but keeps the measurements for the pending CLI reply. */
    wm_capture_abort(&session);
    if (cal.active)
    {
        cal.active = false;
        ppm_resume(wm_filtered_q4(&model.latest, WM_RANK_KNOB));
    }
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
    __set_PRIMASK(mask);
    /* slow_sample and zero_shift finish with the normal readings alone.
     * A full point must finish both fast passes and restore the meter
     * before we try to apply any of the three measurements. */
    if (cal.active && !advance_calibration())
    {
        return;
    }
    mask                   = lock();
    wm_session_t candidate = session;
    __set_PRIMASK(mask);

    bool valid = wm_capture_finish(&candidate);
    mask       = lock();
    /* A USB reset or close can arrive during foreground curve validation. */
    valid = valid && session.capture.state == WM_CAPTURE_READY && !cli_session_changed();
    /* A paired capture is slow_sample. It reports both channels without
     * changing either calibration, even when the readings are valid. */
    if (valid && !candidate.capture.paired)
    {
        session.working = candidate.working;
        session.curves  = candidate.curves;
        wm_model_apply(&model, &session.curves);
    }
    bool abandoned = cal.active && cal.abandoned;
    end_capture();
    __set_PRIMASK(mask);
    app.result = (wm_completion_t){.capture = true, .ok = valid};
    app.job    = abandoned ? IDLE : COMPLETE;
}

bool runtime_save(wm_save_action_t action)
{
    if (!editable() || (unsigned)action > WM_DESTROY_SETTINGS)
    {
        return false;
    }
    /* Accept the request here. service_save() does the flash work on a
     * later pass, once it has stopped the LCD and ADC transfers. */
    app.job    = DRAIN_LCD;
    app.action = action;
    return true;
}

static void service_save(void)
{
    /* Each return leaves app.job at the step that needs more time.
     * Separate ifs let us continue immediately if a step is already done. */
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
        /* request_stop() normally waits for runtime_scan_isr() to finish
         * a block. FAILED also means the hardware has stopped, so waiting
         * for another block in that case would leave the command stuck. */
        if (app.adc != STOPPED && app.adc != FAILED)
        {
            return;
        }
        /* Flash programming can stall the CPU. With both transfers stopped,
         * no ADC block or LCD row needs servicing. TIMER0 keeps sending
         * the last pulse width and TIMER1 counts the time we need to catch
         * up on afterward. */
        app.result = (wm_completion_t){.storage = wm_session_write(&session, app.action)};
        sync_tick_ms();
        app.job = WAIT_RESTART;
        /* Resume even on a write error. Zero selects the same normal scan
         * as before, so adc_start() can reuse the ADC hardware calibration. */
        start_table(0);
    }
    /* A successful write alone is insufficient for an OK reply. Wait for
     * an actual scan or a fault, then let the CLI collect both outcomes. */
    acquisition_t state = app.adc;
    if (state == RUNNING || state == FAILED)
    {
        app.result.restarted = state == RUNNING;
        app.result.ok        = app.result.restarted && app.result.storage == WM_STORE_OK;
        app.job              = COMPLETE;
    }
}

bool runtime_take_completion(wm_completion_t* result)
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
    return app.phase == METER && app.stream == WM_INTERACTIVE && app.job == IDLE && !session.store.destroyed;
}

static void publish_curves(void)
{
    uint32_t mask = lock();
    wm_model_apply(&model, &session.curves);
    __set_PRIMASK(mask);
}

/* Pause interrupts while copying state shared with the ADC interrupt.
 * Restore the saved mask with __set_PRIMASK() so callers that already
 * had interrupts disabled keep them disabled. */
static uint32_t lock(void)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    return mask;
}
