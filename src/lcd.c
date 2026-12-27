/* LCD controller startup, splash artwork, and SPI command/data framing. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "lcd.h"

#include "drawing.h"
#include "middle/spi.h"
#include "splash_decoder.h"
#include "sys_utils.h"
#include "version.h"
#include "wm_hardware.h"

#include <string.h>

// -----------------------------------------------------------------------------
// Controller configuration
// -----------------------------------------------------------------------------

typedef struct
{
    uint8_t command;
    uint8_t word_count;
    uint16_t data[7];
} lcd_register_t;

/* From 0x0800C61C. Commands occupy the low byte of an SPI frame. Register
 * bytes are sent in pairs, high byte first, padding an odd count with zero.
 */
static const lcd_register_t panel_setup[] = {
    {0xB2, 3, {0x0C0C, 0x0033, 0x3300}},     /* Porch control */
    {0xB7, 1, {0x3500}},
    {0x3A, 1, {0x0500}},                     /* RGB565 */
    {0x36, 1, {0x6000}},                     /* Landscape */
    {0xBB, 1, {0x1C00}},
    {0xC2, 1, {0x0100}},
    {0xC3, 1, {0x1200}},
    {0xC4, 1, {0x2000}},
    {0xC6, 1, {0x0F00}},
    {0xD0, 1, {0xA4A2}},
    {0xE0, 7, {0xD000, 0x050D, 0x0F2B, 0x3B44, 0x4A18, 0x0F0B, 0x1F22}},
    {0xE1, 7, {0xD000, 0x050D, 0x102B, 0x3D54, 0x502F, 0x1F1F, 0x1F23}},
    {0x2A, 2, {0, 239}},
    {0x2B, 2, {0, 319}},
};

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static void lcd_write_command(uint16_t command);
static void write_splash_row(const uint16_t row[WM_SPLASH_WIDTH]);

// -----------------------------------------------------------------------------
// Panel startup
// -----------------------------------------------------------------------------

void lcd_init(void)
{
    GPIO_BOP(WM_LCD_CS_PORT) = WM_LCD_CS_PIN;
    delay_ms(5);
    lcd_write_command(0x11);                  /* Sleep out */
    delay_ms(120);

    for (size_t i = 0; i < sizeof(panel_setup) / sizeof(panel_setup[0]); ++i)
    {
        const lcd_register_t *reg = &panel_setup[i];
        lcd_write_command(reg->command);
        for (unsigned word = 0; word < reg->word_count; ++word)
        {
            lcd_write_data(reg->data[word]);
        }
    }
    lcd_write_command(0x29);                  /* Display on */
}

void lcd_draw_splash(const wm_splash_asset_t *images, size_t count)
{
    _Static_assert(WM_SPLASH_WIDTH == WM_LCD_WIDTH && WM_SPLASH_HEIGHT == WM_LCD_HEIGHT,
                   "Splash output must cover the LCD");
    lcd_set_write_window(0, 0, WM_LCD_WIDTH - 1, WM_LCD_HEIGHT - 1);
    if (!count || !splash_decode(&images[ui_random() % count], write_splash_row))
    {
        lcd_clear(0);
    }

    int x = (int)WM_LCD_WIDTH - 2 - (int)strlen(firmware_version) * wm_font_5x10.width;
    lcd_draw_text_5x10(x, 2, firmware_version, 0xFFFF, 0);
}

static void write_splash_row(const uint16_t row[WM_SPLASH_WIDTH])
{
    for (unsigned x = 0; x < WM_SPLASH_WIDTH; ++x)
    {
        lcd_write_data(row[x]);
    }
}

void lcd_clear(uint16_t color)
{
    lcd_fill_rect(0, 0, WM_LCD_WIDTH - 1, WM_LCD_HEIGHT - 1, color);
}

// -----------------------------------------------------------------------------
// Address window and framed transfers
// -----------------------------------------------------------------------------

void lcd_set_write_window(int x_start, int y_start, int x_end, int y_end)
{
    lcd_write_command(0x2A);
    lcd_write_data(x_start);
    lcd_write_data(x_end);
    lcd_write_command(0x2B);
    lcd_write_data(y_start);
    lcd_write_data(y_end);
    lcd_write_command(0x2C);
}

void lcd_write_data(uint16_t data_word)
{
    GPIO_BC(WM_LCD_CS_PORT) = WM_LCD_CS_PIN;
    GPIO_BOP(WM_LCD_DC_PORT) = WM_LCD_DC_PIN;
    spi_transfer_word(data_word);
    GPIO_BOP(WM_LCD_CS_PORT) = WM_LCD_CS_PIN;
}

static void lcd_write_command(uint16_t command)
{
    GPIO_BC(WM_LCD_CS_PORT) = WM_LCD_CS_PIN;
    GPIO_BC(WM_LCD_DC_PORT) = WM_LCD_DC_PIN;
    spi_transfer_word(command);
    GPIO_BOP(WM_LCD_CS_PORT) = WM_LCD_CS_PIN;
}
