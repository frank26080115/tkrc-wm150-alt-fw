/*
 * Command replies, CSV rows and fast samples all leave through the same USB serial port. This
 * file decides what to send when the port is ready and keeps track of bytes still waiting to
 * go out. For example, when fast mode starts, the PC must receive the entire text header
 * before the first binary sample. The ADC can keep collecting readings while a USB transfer is
 * in progress.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "usb_cli/stream.h"

#include "usb_cli/fast_stream.h"
#include "middle/usb_cdc.h"
#include "usb_cli/stream_csv.h"
#include "sys_utils.h"

#define OUTPUT_SIZE (2U * WM_REPLY_SPACE)
#define BATCH_BYTES (WM_FAST_BATCH_PAIRS * WM_FAST_PAIR_BYTES)

_Static_assert(OUTPUT_SIZE >= WM_CSV_CAPACITY, "One CSV row must fit");
_Static_assert(BATCH_BYTES < USB_CDC_PACKET_SIZE, "Avoid a trailing USB ZLP");

// -----------------------------------------------------------------------------
// State and function prototypes
// -----------------------------------------------------------------------------

static uint8_t  output[OUTPUT_SIZE];
static unsigned head, queued;
static uint32_t boundary_ms;
static unsigned interval_ms;

static void emit_csv(wm_stream_t mode);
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

    /* Only end a measurement interval when USB can take the next row.
     * If a 100 ms log stalls until 150 ms, the row covers all 150 ms
     * and the next one is due at 250 ms. Wait for queued text to clear
     * because emit_csv() writes from the start of the same buffer. */
    wm_stream_t mode = runtime_stream();
    if (!queued && (mode == WM_LOG_CSV || mode == WM_ADC_CSV) && get_tick_ms() - boundary_ms >= interval_ms)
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
    /* The PC may keep sending commands. Release each received USB packet without
     * parsing it because only a reset can exit fast mode. */
    usb_cdc_discard_input();
    if (!usb_cdc_tx_ready())
    {
        return;
    }
    if (!queued)
    {
        /* Initially queued includes the start_fast reply and JSON header.
         * Once those bytes have left, reuse the buffer for raw data.
         * Fifteen pairs make 60 bytes, just under a 64-byte USB packet. */
        head   = 0;
        queued = runtime_fast_read(output, BATCH_BYTES);
    }
    transmit();
}

// -----------------------------------------------------------------------------
// Command and session boundaries
// -----------------------------------------------------------------------------

bool stream_start_csv(wm_stream_t mode, unsigned period_ms)
{
    if (!period_ms || mode == WM_FAST || !runtime_start_stream(mode, 0))
    {
        return false;
    }
    boundary_ms = get_tick_ms();
    interval_ms = period_ms;
    return true;
}

void stream_reset(void)
{
    head = queued = 0;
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
        bool            valid = runtime_log_close(&window);
        now                   = valid ? window.millis : get_tick_ms();
        queued                = valid ? wm_csv_measurement(output, &window) : 0;
    }
    else
    {
        wm_runtime_snapshot_t frame;
        runtime_snapshot(&frame);
        now    = frame.now_ms;
        queued = wm_csv_adc(output, now, &frame.meter);
    }

    /* A late row starts the next interval at its actual emission time. */
    boundary_ms = now;
}

// -----------------------------------------------------------------------------
// Ordered transmit queue
// -----------------------------------------------------------------------------

static void transmit(void)
{
    if (queued)
    {
        /* The queue wraps around the end of the array. Send only the contiguous
         * part here. If USB accepts fewer bytes, leave the rest for the next poll. */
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
