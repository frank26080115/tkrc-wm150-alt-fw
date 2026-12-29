/* Compare the fast stream producer with an independent incremental reader. */

#include "usb_cli/fast_stream.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Fixtures and prototypes
// -----------------------------------------------------------------------------

typedef struct
{
    uint16_t voltage, current;
} sample_t;

typedef struct
{
    unsigned next;
    sample_t partial;
} decoder_t;

static void test_wire_examples(void);
static void test_raw_stream(void);
static void test_stall_and_reconnect(void);
static void test_resync(void);
static sample_t stimulus(unsigned index);
static size_t decode(decoder_t *reader, const uint8_t *bytes, size_t length, sample_t *out);

// -----------------------------------------------------------------------------
// Host acceptance tests
// -----------------------------------------------------------------------------

int main(void)
{
    test_wire_examples();
    test_raw_stream();
    test_stall_and_reconnect();
    test_resync();
    puts("WM150 fast stream encoding, loss and resynchronization tests passed");
    return 0;
}

static bool push_pair(wm_fast_stream_t *q, uint16_t voltage, uint16_t current)
{
    uint16_t codes[] = {voltage, current};
    return wm_fast_push(q, codes, 1);
}

static void test_wire_examples(void)
{
    static const uint8_t expected[] = {
        0x00, 0x40, 0x80, 0xC0,
        0x3C, 0x6A, 0xA3, 0xC4,
        0x3F, 0x7F, 0xBF, 0xFF
    };
    wm_fast_stream_t q;
    wm_fast_init(&q);
    assert(push_pair(&q, 0, 0));
    assert(push_pair(&q, 0xABC, 0x123));
    assert(push_pair(&q, 0xFFF, 0xFFF));
    assert(!push_pair(&q, 4096, 0));
    assert(!push_pair(&q, 0, 4096));
    uint8_t bytes[16] = {0};
    assert(wm_fast_read(&q, bytes, 3) == 0);
    assert(wm_fast_read(&q, bytes, 7) == 4 && bytes[4] == 0);
    assert(wm_fast_read(&q, bytes + 4, 12) == 8);
    assert(!memcmp(bytes, expected, sizeof(expected)));
    assert(wm_fast_read(&q, bytes, sizeof(bytes)) == 0);
    assert(q.total == 5 && q.dropped == 2);
}

static void test_raw_stream(void)
{
    wm_fast_stream_t q;
    uint8_t wire[48000];
    unsigned written = 0;
    wm_fast_init(&q);
    for (unsigned i = 0; i < 12000; ++i)
    {
        sample_t sample = stimulus(i);
        assert(push_pair(&q, sample.voltage, sample.current));
        /* Vary transfer size to force reads across the physical ring wrap. */
        if (i % 13 == 12)
        {
            assert(wm_fast_read(&q, wire + written, 60) == 52);
            written += 52;
        }
    }
    written += wm_fast_read(&q, wire + written, sizeof(wire) - written);
    assert(written == sizeof(wire) && q.total == 12000 && q.dropped == 0);
    assert(memchr(wire, '\r', written) && memchr(wire, '\n', written));

    decoder_t reader = {0};
    unsigned received = 0;
    for (unsigned pos = 0; pos < written; )
    {
        sample_t samples[16];
        unsigned chunk = (pos % 61) + 1;
        if (chunk > written - pos)
        {
            chunk = written - pos;
        }
        size_t count = decode(&reader, wire + pos, chunk, samples);
        for (size_t i = 0; i < count; ++i)
        {
            sample_t expected = stimulus(received++);
            assert(samples[i].voltage == expected.voltage && samples[i].current == expected.current);
        }
        pos += chunk;
    }
    assert(received == 12000 && reader.next == 0);
}

static void test_stall_and_reconnect(void)
{
    wm_fast_stream_t q;
    wm_fast_init(&q);
    uint8_t packet[60];
    assert(sizeof(q.bytes) == 1920);
    for (unsigned i = 0; i < 600; ++i)
    {
        assert(push_pair(&q, i, 4095 - i) == (i < 480));
    }
    assert(q.total == 600 && q.dropped == 120);
    assert(wm_fast_read(&q, packet, sizeof(packet)) == 60);
    for (unsigned i = 600; i < 615; ++i)
    {
        assert(push_pair(&q, i, 4095 - i));
    }

    /* Verify the transfer already in progress after recycled slots are
     * overwritten, then drain the old queue followed by the new samples. */
    decoder_t reader = {0};
    for (unsigned i = 0; i < 495; i += 15)
    {
        sample_t samples[15];
        if (i)
        {
            assert(wm_fast_read(&q, packet, sizeof(packet)) == 60);
        }
        assert(decode(&reader, packet, sizeof(packet), samples) == 15);
        for (unsigned j = 0; j < 15; ++j)
        {
            unsigned code = i + j + (i >= 480 ? 120 : 0);
            assert(samples[j].voltage == code && samples[j].current == 4095 - code);
        }
    }
    assert(!wm_fast_read(&q, packet, sizeof(packet)));
    for (unsigned i = 0; i < 480; ++i)
    {
        assert(push_pair(&q, 0, 0));
    }
    wm_fast_discard(&q);
    assert(q.discarded == 480 && q.dropped == 120 && q.total == 1095);
    assert(push_pair(&q, 123, 456));
    assert(wm_fast_read(&q, packet, sizeof(packet)) == 4);
    sample_t fresh;
    assert(decode(&reader, packet, 4, &fresh) == 1);
    assert(fresh.voltage == 123 && fresh.current == 456);
}

static void test_resync(void)
{
    wm_fast_stream_t q;
    wm_fast_init(&q);
    for (unsigned i = 0; i < 3; ++i)
    {
        assert(push_pair(&q, i, 777 + i));
    }
    uint8_t bytes[12];
    assert(wm_fast_read(&q, bytes, sizeof(bytes)) == 12);
    for (unsigned lost = 4; lost < 8; ++lost)
    {
        decoder_t reader = {0};
        sample_t samples[3];
        assert(decode(&reader, bytes, lost, samples) == 1);
        assert(decode(&reader, bytes + lost + 1, 11 - lost, samples + 1) == 1);
        assert(samples[0].voltage == 0 && samples[0].current == 777);
        assert(samples[1].voltage == 2 && samples[1].current == 779);
        assert(reader.next == 0);
    }

    /* A whole missing pair leaves a valid tag sequence across the gap. */
    decoder_t reader = {0};
    sample_t samples[2];
    assert(decode(&reader, bytes, 4, samples) == 1 && reader.next == 0);
    assert(decode(&reader, bytes + 8, 4, samples + 1) == 1 && reader.next == 0);
    assert(samples[0].voltage == 0 && samples[0].current == 777);
    assert(samples[1].voltage == 2 && samples[1].current == 779);
}

// -----------------------------------------------------------------------------
// Input pattern and independent PC reader
// -----------------------------------------------------------------------------

static sample_t stimulus(unsigned index)
{
    if (index < 1000)
    {
        return index % 2 ? (sample_t){4095, 0} : (sample_t){0, 4095};
    }
    if (index < 2000)
    {
        return (sample_t){index == 1500 ? 4095 : 0, index == 1501 ? 4095 : 0};
    }
    return (sample_t){index % 4096, (index * 37 + 119) % 4096};
}

static size_t decode(decoder_t *reader, const uint8_t *bytes, size_t length, sample_t *out)
{
    size_t count = 0;
    for (size_t i = 0; i < length; ++i)
    {
        unsigned tag = bytes[i] / 64;
        unsigned data = bytes[i] % 64;
        if (tag == 0)
        {
            reader->partial.voltage = data;
            reader->next = 1;
        }
        else if (tag != reader->next)
        {
            reader->next = 0;
        }
        else if (tag == 1)
        {
            reader->partial.voltage += 64 * data;
            reader->next = 2;
        }
        else if (tag == 2)
        {
            reader->partial.current = data;
            reader->next = 3;
        }
        else
        {
            reader->partial.current += 64 * data;
            out[count++] = reader->partial;
            reader->next = 0;
        }
    }
    return count;
}
