#ifndef WM150_FAST_STREAM_H
#define WM150_FAST_STREAM_H

/* Tagged raw samples. One DMA producer, one foreground consumer. */
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WM_FAST_CAPACITY   480U /* Pairs */
#define WM_FAST_PAIR_BYTES 4U

typedef struct
{
    uint8_t     bytes[WM_FAST_CAPACITY * WM_FAST_PAIR_BYTES];
    atomic_uint head, tail;
    /* Snapshot with the producer excluded. Counts wrap modulo 2^32. */
    uint32_t total;     /* Pairs submitted, including drops */
    uint32_t dropped;   /* Incoming pairs rejected by the producer */
    uint32_t discarded; /* Queued pairs flushed on reconnect */
} wm_fast_stream_t;

/* Initialize once before enabling two-channel acquisition. */
void wm_fast_init(wm_fast_stream_t* q);
/* Publish a complete interleaved voltage/current block or drop it whole.
 * Count is the number of pairs, not the number of ADC halfwords. */
bool wm_fast_push(wm_fast_stream_t* q, const uint16_t* codes, unsigned count);

/* Foreground only. Copy and consume complete pairs. Capacity and result
 * are bytes. Keep the returned data until the transport accepts it. */
unsigned wm_fast_available(const wm_fast_stream_t* q); /* Complete pairs */
size_t   wm_fast_read(wm_fast_stream_t* q, uint8_t* out, size_t capacity);
void     wm_fast_discard(wm_fast_stream_t* q);

#endif /* WM150_FAST_STREAM_H */
