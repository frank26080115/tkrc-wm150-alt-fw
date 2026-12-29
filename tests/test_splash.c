/* Check the linked artwork and exercise both RLE layouts at each scale. */

#include "screen/splash_decoder.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned rows;
static unsigned test_scale;

static void test_mode(unsigned scale, unsigned colors);
static void check_row(const uint16_t *row);

int main(void)
{
    for (size_t i = 0; i < wm_splash_count; ++i)
    {
        rows = 0;
        assert(splash_decode(&wm_splash_images[i], check_row));
        assert(rows == 240);
    }
    test_mode(1, 8);
    test_mode(1, 4);
    test_mode(2, 8);
    test_mode(2, 4);
    puts("Splash tests passed");
    return 0;
}

static void test_mode(unsigned scale, unsigned colors)
{
    /* One blue pixel offsets the full-length magenta runs across row
     * boundaries. End with a short run and a single green pixel. */
    uint8_t data[24 + 2400 + 2] = {0};
    const unsigned header = 8 + colors * 2;
    const unsigned max_run = colors == 8 ? 32 : 64;
    const unsigned runs = (320 * 240 / (scale * scale)) / max_run;
    const unsigned size = header + runs + 2;
    data[0] = (uint8_t)size;
    data[1] = (uint8_t)(size >> 8);
    data[4] = (uint8_t)(320 / scale);
    data[5] = (320 / scale) >> 8;
    data[6] = 240 / scale;
    data[7] = colors == 8 ? 3 : 2;
    data[8] = 0x1f;
    data[10] = 0xe0;
    data[11] = 0x07;
    data[header - 2] = 0x1f;
    data[header - 1] = 0xf8;
    memset(data + header + 1, 0xff, runs - 1);
    data[size - 2] = 0xff - 2 * colors;
    data[size - 1] = 1;

    wm_splash_asset_t asset = {data, size};
    test_scale = scale;
    rows = 0;
    assert(splash_decode(&asset, check_row));
    assert(rows == 240);

    /* A rejected record must leave the display untouched. */
    rows = 0;
    assert(!splash_decode(NULL, check_row));
    assert(!splash_decode(&asset, NULL));
    asset.size = 7;
    assert(!splash_decode(&asset, check_row));
    asset.size = size;
    data[size - 1] += colors;  /* one extra pixel */
    assert(!splash_decode(&asset, check_row));
    data[size - 1] -= colors;
    data[size - 2] -= colors;  /* one missing pixel */
    assert(!splash_decode(&asset, check_row));
    data[size - 2] += colors;
    asset.size--;
    assert(!splash_decode(&asset, check_row));
    asset.size++;
    data[3] = 1;
    assert(!splash_decode(&asset, check_row));
    data[3] = 0;
    data[7] = 255;
    assert(!splash_decode(&asset, check_row));
    data[7] = colors == 8 ? 3 : 2;
    data[4]++;
    assert(!splash_decode(&asset, check_row));
    data[4]--;
    data[6] = scale == 1 ? 120 : 240;  /* mismatched width and height */
    assert(!splash_decode(&asset, check_row));
    assert(rows == 0);
}

static void check_row(const uint16_t *row)
{
    assert(rows < 240);
    if (test_scale)
    {
        for (unsigned x = 0; x < 320; ++x)
        {
            bool first = rows < test_scale && x < test_scale;
            bool last = rows >= 240 - test_scale && x >= 320 - test_scale;
            assert(row[x] == (first ? 0x001f : last ? 0x07e0 : 0xf81f));
        }
    }
    ++rows;
}
