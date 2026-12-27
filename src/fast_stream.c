/* Single-producer queue for the WM150 fast voltage/current stream. */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "fast_stream.h"
#include "wm_consts.h"

#include <string.h>

/* Track two laps so full and empty differ without sacrificing a slot.
 * A free-running 32-bit cursor modulo 480 would jump at integer wrap. */
#define CURSOR_LIMIT (2U * WM_FAST_CAPACITY)

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "The DMA writer requires lock-free cursors");
_Static_assert(WM_ADC_FULL_SCALE == 4095U, "Fast tags require 12-bit samples");

static unsigned advance(unsigned cursor, unsigned count);
static unsigned available(unsigned head, unsigned tail);
static unsigned slot(unsigned cursor);

// -----------------------------------------------------------------------------
// Producer
// -----------------------------------------------------------------------------

void wm_fast_init(wm_fast_stream_t *q)
{
    atomic_init(&q->head, 0);
    atomic_init(&q->tail, 0);
    q->total = q->dropped = q->discarded = 0;
}

bool wm_fast_push(wm_fast_stream_t *q, uint16_t voltage, uint16_t current)
{
    unsigned head = atomic_load_explicit(&q->head, memory_order_relaxed);
    unsigned tail = atomic_load_explicit(&q->tail, memory_order_acquire);
    ++q->total;
    if (available(head, tail) == WM_FAST_CAPACITY ||
        voltage > WM_ADC_FULL_SCALE || current > WM_ADC_FULL_SCALE)
    {
        ++q->dropped;
        return false;
    }

    uint8_t *pair = q->bytes + slot(head) * WM_FAST_PAIR_BYTES;
    pair[0] = voltage & 0x3FU;
    pair[1] = 0x40U | (voltage >> 6);
    pair[2] = 0x80U | (current & 0x3FU);
    pair[3] = 0xC0U | (current >> 6);
    atomic_store_explicit(&q->head, advance(head, 1), memory_order_release);
    return true;
}

// -----------------------------------------------------------------------------
// Consumer
// -----------------------------------------------------------------------------

size_t wm_fast_read(wm_fast_stream_t *q, uint8_t *out, size_t capacity)
{
    unsigned tail = atomic_load_explicit(&q->tail, memory_order_relaxed);
    unsigned head = atomic_load_explicit(&q->head, memory_order_acquire);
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
    unsigned room = sizeof(q->bytes) - first;
    memcpy(out, q->bytes + first, bytes < room ? bytes : room);
    if (bytes > room)
    {
        memcpy(out + room, q->bytes, bytes - room);
    }
    atomic_store_explicit(&q->tail, advance(tail, count), memory_order_release);
    return bytes;
}

unsigned wm_fast_available(const wm_fast_stream_t *q)
{
    unsigned tail = atomic_load_explicit(&q->tail, memory_order_relaxed);
    unsigned head = atomic_load_explicit(&q->head, memory_order_acquire);
    return available(head, tail);
}

void wm_fast_discard(wm_fast_stream_t *q)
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
