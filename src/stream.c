/* Ordered console replies, emission-time CSV and terminal raw data over CDC.
 * The DMA writer never waits for the host or touches the packet in flight. */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "stream.h"

#include "fast_stream.h"
#include "middle/usb_cdc.h"
#include "stream_csv.h"
#include "sys_utils.h"

#define OUTPUT_SIZE (2U * WM_REPLY_SPACE)
#define BATCH_PAIRS 15U
#define BATCH_BYTES (BATCH_PAIRS * WM_FAST_PAIR_BYTES)

_Static_assert(OUTPUT_SIZE >= WM_CSV_CAPACITY, "One CSV row must fit");
_Static_assert(BATCH_BYTES < USB_CDC_PACKET_SIZE, "Avoid a trailing USB ZLP");

// -----------------------------------------------------------------------------
// State and function prototypes
// -----------------------------------------------------------------------------

static uint8_t output[OUTPUT_SIZE];
static unsigned head, queued;
static uint32_t boundary_ms, dropped;
static unsigned interval_ms;
static bool partial_batch;

static void emit_csv(wm_stream_t mode);
static void prepare_batch(void);
static void transmit(void);

// -----------------------------------------------------------------------------
// Foreground service
// -----------------------------------------------------------------------------

void stream_poll(void)
{
    if (!usb_cdc_tx_ready())
    {
        return;
    }

    /* Never close a window behind an older row or its acknowledgement.
     * When empty, reuse the start of the queue as a contiguous line buffer. */
    wm_stream_t mode = runtime_stream();
    if (!queued && (mode == WM_LOG_CSV || mode == WM_ADC_CSV) &&
        get_tick_ms() - boundary_ms >= interval_ms)
    {
        emit_csv(mode);
    }
    transmit();
}

void stream_fast_poll(void)
{
    if (usb_cdc_new_session())
    {
        /* This also abandons a stalled entry acknowledgement. A reconnect
         * starts with fresh raw pairs, without an invitation or a new OK. */
        stream_reset();
        runtime_session_lost();
    }
    usb_cdc_discard_input();
    if (!usb_cdc_tx_ready())
    {
        return;
    }
    if (!queued)
    {
        prepare_batch();
    }
    transmit();
}

// -----------------------------------------------------------------------------
// Command and session boundaries
// -----------------------------------------------------------------------------

bool stream_start(wm_stream_t mode, unsigned period_ms)
{
    if (!period_ms || !runtime_start_stream(mode))
    {
        return false;
    }
    boundary_ms = get_tick_ms();
    interval_ms = period_ms;
    dropped = 0;
    return true;
}

bool stream_stop(wm_stream_t mode, uint32_t *losses)
{
    if (!runtime_stop_stream(mode))
    {
        return false;
    }
    *losses = dropped;
    return true;
}

void stream_reset(void)
{
    head = queued = 0;
    partial_batch = false;
}

// -----------------------------------------------------------------------------
// Record production
// -----------------------------------------------------------------------------

static void emit_csv(wm_stream_t mode)
{
    uint32_t now;
    head = 0;
    if (mode == WM_LOG_CSV)
    {
        wm_log_window_t window;
        bool valid = runtime_log_close(&window);
        now = valid ? window.millis : get_tick_ms();
        queued = valid ? wm_csv_measurement(output, &window) : 0;
    }
    else
    {
        wm_runtime_snapshot_t frame;
        runtime_snapshot(&frame);
        now = frame.now_ms;
        queued = wm_csv_adc(output, now, &frame.meter);
    }

    /* One late row covers the entire extended interval. Count skipped
     * deadlines and count the final one too if the input was invalid. */
    dropped += (now - boundary_ms) / interval_ms - (queued != 0);
    boundary_ms = now;
}

static void prepare_batch(void)
{
    unsigned count = runtime_fast_available();
    if (!count)
    {
        return;
    }
    if (count < BATCH_PAIRS)
    {
        /* A batch fills in 630 us. Flush a short tail if an ADC outage
         * interrupts the stream, even when there are no further scans. */
        if (!partial_batch)
        {
            boundary_ms = get_tick_ms();
            partial_batch = true;
        }
        if (get_tick_ms() - boundary_ms < 2U)
        {
            return;
        }
    }
    partial_batch = false;
    head = 0;
    queued = runtime_fast_read(output, BATCH_BYTES);
}

// -----------------------------------------------------------------------------
// Ordered transmit queue
// -----------------------------------------------------------------------------

static void transmit(void)
{
    if (queued)
    {
        unsigned span = OUTPUT_SIZE - head;
        unsigned sent = usb_cdc_write(output + head, queued < span ? queued : span);
        queued -= sent;
        head = (head + sent) % OUTPUT_SIZE;
    }
}

unsigned stream_space(void)
{
    return OUTPUT_SIZE - queued;
}

void stream_put(char c)
{
    if (stream_space())
    {
        output[(head + queued) % OUTPUT_SIZE] = (uint8_t)c;
        ++queued;
    }
}
