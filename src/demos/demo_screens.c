/*
 * The number supplied to show_demo selects a splash image, a saved meter screen or the boot
 * artwork. This file chooses the matching image data and sends it to the panel in the same
 * orientation as the running meter. Even the plots and readings are part of the picture, so
 * they stay still for the camera.
 */
#include "demo_cli.h"
#include "screen/lcd.h"
#include "middle/spi.h"
#include "screen/splash_decoder.h"
#include "screens.h"

static void draw_screenshot(const uint8_t* runs, size_t size);
static void draw_row(const uint16_t* row);

bool demo_show(unsigned index)
{
    if (index > 9 || (index < 5 && index >= wm_splash_count))
    {
        return false;
    }

    spi_begin_transfer();
    if (index < 5)
    {
        /* A one-element collection fixes the choice and preserves the version. */
        lcd_draw_splash(&wm_splash_images[index], 1);
    }
    else
    {
        lcd_set_write_window(0, 0, WM_SPLASH_WIDTH - 1, WM_SPLASH_HEIGHT - 1);
        if (index == 9)
        {
            const wm_splash_asset_t boot = {boot_record, sizeof boot_record};
            if (!splash_decode(&boot, draw_row))
            {
                return false;
            }
        }
        else
        {
            const unsigned i = index - 5;
            draw_screenshot(screens[i].runs, screens[i].size);
        }
    }
    return !spi_transfer_failed();
}

static void draw_screenshot(const uint8_t* runs, size_t size)
{
    for (size_t pos = 0; pos < size; pos += 2)
    {
        uint16_t color = palette[runs[pos + 1]];
        for (unsigned n = runs[pos]; n; --n)
        {
            lcd_write_data(color);
        }
    }
}

static void draw_row(const uint16_t* row)
{
    for (unsigned x = 0; x < WM_SPLASH_WIDTH; ++x)
    {
        lcd_write_data(row[x]);
    }
}
