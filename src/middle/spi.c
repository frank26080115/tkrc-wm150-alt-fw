/* SPI1 transport. The stock LCD path polls the peripheral for each word. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "middle/spi.h"

#include "wm_hardware.h"

// -----------------------------------------------------------------------------
// Display bus
// -----------------------------------------------------------------------------

void setup_display_spi1(void)
{
    spi_parameter_struct config = {
        .device_mode = SPI_MASTER,
        .trans_mode = SPI_TRANSMODE_FULLDUPLEX,
        .frame_size = WM_LCD_SPI_FRAME_SIZE,
        .nss = SPI_NSS_SOFT,
        .endian = SPI_ENDIAN_MSB,
        .clock_polarity_phase = WM_LCD_SPI_CLOCK_MODE,
        .prescale = SPI_PSC_2,
    };

    rcu_periph_clock_enable(RCU_SPI1);
    spi_i2s_deinit(WM_LCD_SPI);
    gpio_init(WM_LCD_SPI_PORT, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ,
              WM_LCD_SPI_SCK_PIN | WM_LCD_SPI_MOSI_PIN);
    gpio_init(WM_LCD_SPI_PORT, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, WM_LCD_SPI_MISO_PIN);
    spi_init(WM_LCD_SPI, &config);
    spi_enable(WM_LCD_SPI);
}

void spi_transfer_word(uint16_t word)
{
    while ((SPI_STAT(WM_LCD_SPI) & SPI_STAT_TBE) == 0U)
    {
    }
    SPI_DATA(WM_LCD_SPI) = word;

    /* Wait for the complete frame before releasing CS. Drain the unused reply. */
    while ((SPI_STAT(WM_LCD_SPI) & SPI_STAT_RBNE) == 0U)
    {
    }
    (void)SPI_DATA(WM_LCD_SPI);
}
