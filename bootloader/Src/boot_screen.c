/*
 * The bootloader can display a picture while it waits for a firmware update. It reuses the
 * application's LCD setup and splash decoder, but only needs to draw one image. The small
 * timing and SPI helpers here let it send pixels directly without starting the meter, setting
 * up background row transfers or drawing the application version.
 */
#include "boot_screen.h"

#if WM_BOOT_SCREEN
#include "beep.h"
#include "boot.h"
#include "screen/lcd.h"
#include "middle/spi.h"
#include "screen/splash_decoder.h"
#include "sys_utils.h"
#include "wm_hardware.h"

static bool failed;

static void setup_panel_bus(void);
static void write_row(const uint16_t row[WM_SPLASH_WIDTH]);

// -----------------------------------------------------------------------------
// One full-screen transfer, including the black border
// -----------------------------------------------------------------------------

void boot_screen_show(void)
{
    _Static_assert(WM_SPLASH_WIDTH == WM_LCD_WIDTH && WM_SPLASH_HEIGHT == WM_LCD_HEIGHT,
                   "Boot artwork must cover the panel");
    failed = false;
    setup_panel_bus();
    lcd_init();
    if (!failed && wm_splash_count)
    {
        lcd_set_write_window(0, 0, WM_LCD_WIDTH - 1, WM_LCD_HEIGHT - 1);
        if (splash_decode(&wm_splash_images[0], write_row) && !failed)
        {
            GPIO_BC(WM_SPLASH_OUTPUT_PORT) = WM_SPLASH_OUTPUT_PIN;
        }
    }
    /* The LCD retains the frame. Leave CS high and the SPI peripheral
     * in its reset state for the application on an enumeration timeout. */
    GPIO_BOP(WM_LCD_CS_PORT) = WM_LCD_CS_PIN;
    rcu_periph_reset_enable(RCU_SPI1RST);
    rcu_periph_reset_disable(RCU_SPI1RST);
    rcu_periph_clock_disable(RCU_SPI1);
}

static void setup_panel_bus(void)
{
    /* GPIOA/B clocks are already on. Keep SWD and the PB11 timer remap. */
    rcu_periph_clock_enable(RCU_AF);
    gpio_pin_remap_config(GPIO_SWJ_SWDPENABLE_REMAP, ENABLE);
    GPIO_BOP(WM_SPLASH_OUTPUT_PORT) = WM_SPLASH_OUTPUT_PIN;
    gpio_init(WM_SPLASH_OUTPUT_PORT, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, WM_SPLASH_OUTPUT_PIN);
    GPIO_BOP(WM_LCD_CS_PORT) = WM_LCD_CS_PIN;
    GPIO_BC(WM_LCD_DC_PORT) = WM_LCD_DC_PIN;
    gpio_init(GPIOB, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, WM_LCD_CS_PIN | WM_LCD_DC_PIN);
    gpio_init(WM_LCD_SPI_PORT, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ,
              WM_LCD_SPI_SCK_PIN | WM_LCD_SPI_MOSI_PIN);
    gpio_init(WM_LCD_SPI_PORT, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, WM_LCD_SPI_MISO_PIN);

    /* Match the application's write-only, MSB-first 18 MHz SPI1 bus. */
    rcu_periph_clock_enable(RCU_SPI1);
    SPI_CTL0(WM_LCD_SPI) = SPI_MASTER | SPI_NSS_SOFT | SPI_TRANSMODE_BDTRANSMIT |
                           WM_LCD_SPI_FRAME_SIZE | WM_LCD_SPI_CLOCK_MODE | SPI_PSC_2;
    SPI_CTL0(WM_LCD_SPI) |= SPI_CTL0_SPIEN;
}

static void write_row(const uint16_t row[WM_SPLASH_WIDTH])
{
    beep_poll();
    for (unsigned x = 0; x < WM_SPLASH_WIDTH && !failed; ++x)
    {
        lcd_write_data(row[x]);
    }
}

// -----------------------------------------------------------------------------
// Synchronous hooks used by the shared lcd.c
// -----------------------------------------------------------------------------

void delay_ms(uint32_t ms)
{
    boot_delay_ms(ms);
}

void spi_transfer_word(uint16_t word)
{
    if (failed)
    {
        return;
    }
    /* Each word drains before lcd.c releases CS. A stalled display must
     * never prevent USB recovery, even with an invalid application. */
    SPI_DATA(WM_LCD_SPI) = word;
    for (unsigned i = 0; i < 1024U; ++i)
    {
        if ((SPI_STAT(WM_LCD_SPI) & (SPI_STAT_TBE | SPI_STAT_TRANS)) == SPI_STAT_TBE)
        {
            return;
        }
    }
    failed = true;
}
#endif
