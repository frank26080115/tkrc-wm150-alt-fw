/*
 * In PC stream mode each measurement consists of a voltage and a current reading. Each reading
 * takes 12 bits, so we split it across two bytes and use the top two bits of each byte to
 * identify its place in the pair. The ADC interrupt puts complete batches into a circular
 * buffer for USB to collect later. If the buffer is full, the incoming batch is dropped so
 * sampling can continue.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "usb_cli/fast_stream.h"
#include "wm_consts.h"

#include <string.h>

/* The queue has 480 slots but the read and write positions count through
 * two laps. For example, tail 0 and head 0 mean empty. Tail 0 and head
 * 480 mean full. Both heads point at physical slot 0, but the extra lap
 * lets available() tell them apart. Wrap at 960 to stay in step with
 * the slots even on a long run. */
#define CURSOR_LIMIT (2U * WM_FAST_CAPACITY)

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "The DMA writer requires lock-free cursors");
_Static_assert(WM_ADC_FULL_SCALE == 4095U, "Fast tags require 12-bit samples");
_Static_assert(WM_FAST_CAPACITY % WM_FAST_BATCH_PAIRS == 0, "Whole DMA batches");

static unsigned advance(unsigned cursor, unsigned count);
static unsigned available(unsigned head, unsigned tail);
static unsigned slot(unsigned cursor);

// -----------------------------------------------------------------------------
// Producer
// -----------------------------------------------------------------------------

void wm_fast_init(wm_fast_stream_t* q)
{
    atomic_init(&q->head, 0);
    atomic_init(&q->tail, 0);
    q->total = q->dropped = q->discarded = 0;
}

bool wm_fast_push(wm_fast_stream_t* q, const uint16_t* codes, unsigned count)
{
    /* head is where the ADC interrupt will write next. tail is where USB will read
     * next. Each side updates only its own index after it finishes using the
     * corresponding slots. */
    unsigned head = atomic_load_explicit(&q->head, memory_order_relaxed);
    unsigned tail = atomic_load_explicit(&q->tail, memory_order_acquire);
    q->total += count;
    if (count > WM_FAST_CAPACITY - available(head, tail))
    {
        q->dropped += count;
        return false;
    }

    /* Reserve and publish once per DMA half, keeping barriers out of the loop. */
    unsigned pos = slot(head);
    for (unsigned i = 0; i < count; ++i)
    {
        uint16_t voltage = *codes++;
        uint16_t current = *codes++;
        /* A set bit above bit 11 in either reading would overwrite a tag. Reject
         * the whole batch. Until head moves, USB cannot see even the pairs already
         * encoded by this call. */
        if ((voltage | current) > WM_ADC_FULL_SCALE)
        {
            q->dropped += count;
            return false;
        }
        uint8_t* pair = q->bytes + pos * WM_FAST_PAIR_BYTES;
        pair[0]       = voltage & 0x3FU;
        pair[1]       = 0x40U | (voltage >> 6);
        pair[2]       = 0x80U | (current & 0x3FU);
        pair[3]       = 0xC0U | (current >> 6);
        if (++pos == WM_FAST_CAPACITY)
        {
            pos = 0;
        }
    }
    atomic_store_explicit(&q->head, advance(head, count), memory_order_release);
    return true;
}

// -----------------------------------------------------------------------------
// Consumer
// -----------------------------------------------------------------------------

size_t wm_fast_read(wm_fast_stream_t* q, uint8_t* out, size_t capacity)
{
    unsigned tail  = atomic_load_explicit(&q->tail, memory_order_relaxed);
    unsigned head  = atomic_load_explicit(&q->head, memory_order_acquire);
    unsigned count = available(head, tail);
    if (count > capacity / WM_FAST_PAIR_BYTES)
    {
        count = capacity / WM_FAST_PAIR_BYTES;
    }
    if (!count)
    {
        return 0;
    }

    /* Keep both spans reserved until all bytes are in consumer-owned RAM.
     * The DMA interrupt can continue to fill other slots during the copy. */
    unsigned first = slot(tail) * WM_FAST_PAIR_BYTES;
    unsigned bytes = count * WM_FAST_PAIR_BYTES;
    unsigned room  = sizeof(q->bytes) - first;
    memcpy(out, q->bytes + first, bytes < room ? bytes : room);
    /* A batch crossing the end of the circular buffer needs a second copy from the
     * beginning to make one continuous USB packet. */
    if (bytes > room)
    {
        memcpy(out + room, q->bytes, bytes - room);
    }
    atomic_store_explicit(&q->tail, advance(tail, count), memory_order_release);
    return bytes;
}

unsigned wm_fast_available(const wm_fast_stream_t* q)
{
    unsigned tail = atomic_load_explicit(&q->tail, memory_order_relaxed);
    unsigned head = atomic_load_explicit(&q->head, memory_order_acquire);
    return available(head, tail);
}

void wm_fast_discard(wm_fast_stream_t* q)
{
    unsigned tail = atomic_load_explicit(&q->tail, memory_order_relaxed);
    unsigned head = atomic_load_explicit(&q->head, memory_order_acquire);
    q->discarded += available(head, tail);
    atomic_store_explicit(&q->tail, head, memory_order_release);
}

// -----------------------------------------------------------------------------
// Cursor arithmetic
// -----------------------------------------------------------------------------

static unsigned advance(unsigned cursor, unsigned count)
{
    unsigned next = cursor + count;
    return next >= CURSOR_LIMIT ? next - CURSOR_LIMIT : next;
}

static unsigned available(unsigned head, unsigned tail)
{
    return (head >= tail ? head : head + CURSOR_LIMIT) - tail;
}

static unsigned slot(unsigned cursor)
{
    return cursor >= WM_FAST_CAPACITY ? cursor - WM_FAST_CAPACITY : cursor;
}
