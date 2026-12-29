/*
 * The display receives commands and pixel colors over a serial connection called SPI1. Short
 * transfers send individual words. For a full row of pixels, DMA0 channel 4 feeds the data to
 * SPI1 while the CPU does other work. The last word can still be leaving the chip after DMA
 * finishes, so the caller can also check when the bus is idle.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "middle/spi.h"

#include "sys_utils.h"
#include "wm_hardware.h"

#include <stdatomic.h>

#define TX_DMA         WM_LCD_SPI_DMA_PERIPH
#define TX_CHANNEL     WM_LCD_SPI_DMA_CHANNEL
#define TX_CTL         DMA_CHCTL(TX_DMA, TX_CHANNEL)
#define TX_FLAGS(bits) DMA_FLAG_ADD((bits), TX_CHANNEL)
#define TX_CONFIG                                                                                                      \
    (DMA_CHXCTL_DIR | DMA_CHXCTL_MNAGA | DMA_PERIPHERAL_WIDTH_16BIT | DMA_MEMORY_WIDTH_16BIT | DMA_PRIORITY_MEDIUM |   \
     DMA_INT_FTF | DMA_INT_ERR)
#define ROW_TIMEOUT_MS 5U /* A 320-word row takes about 285 us at 18 MHz. */

_Static_assert(TX_DMA == DMA0 && TX_CHANNEL == DMA_CH4, "SPI1 TX interrupt binding");

// -----------------------------------------------------------------------------
// State and function prototypes
// -----------------------------------------------------------------------------

static volatile bool row_active, failed;
static uint32_t      started_ms;

static void configure_spi(void);
static void release_row(bool error);
static bool word_finished(void);
static void reset_stalled_spi(void);

// -----------------------------------------------------------------------------
// Bus startup and synchronous words
// -----------------------------------------------------------------------------

void setup_display_spi1(void)
{
    rcu_periph_clock_enable(RCU_SPI1);
    rcu_periph_clock_enable(RCU_DMA0);
    gpio_init(WM_LCD_SPI_PORT, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, WM_LCD_SPI_SCK_PIN | WM_LCD_SPI_MOSI_PIN);
    gpio_init(WM_LCD_SPI_PORT, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, WM_LCD_SPI_MISO_PIN);
    configure_spi();

    /* DMA0 is shared with the higher-priority ADC. Clear only CH4 flags. */
    TX_CTL                          = 0;
    DMA_INTC(TX_DMA)                = TX_FLAGS(DMA_FLAG_G);
    DMA_CHPADDR(TX_DMA, TX_CHANNEL) = (uintptr_t)&SPI_DATA(WM_LCD_SPI);
    NVIC_SetPriority(WM_LCD_SPI_DMA_IRQ, 3U);
    NVIC_ClearPendingIRQ(WM_LCD_SPI_DMA_IRQ);
    NVIC_EnableIRQ(WM_LCD_SPI_DMA_IRQ);
}

void spi_transfer_word(uint16_t word)
{
    /* Each preceding command or data word already drained the shifter.
     * Limit polling even if SPI stalls during startup or window setup. */
    if (!word_finished())
    {
        reset_stalled_spi();
        return;
    }
    SPI_DATA(WM_LCD_SPI) = word;
    for (unsigned i = 0; i < 1024U; ++i)
    {
        if (word_finished())
        {
            return;
        }
    }
    reset_stalled_spi();
}

// -----------------------------------------------------------------------------
// Asynchronous meter rows
// -----------------------------------------------------------------------------

void spi_begin_transfer(void)
{
    failed     = false;
    started_ms = get_tick_ms();
}

bool spi_send_row(const uint16_t* pixels, unsigned count)
{
    if (row_active || failed || !pixels || !count || count > WM_LCD_WIDTH)
    {
        return false;
    }

    DMA_CHMADDR(TX_DMA, TX_CHANNEL) = (uintptr_t)pixels;
    DMA_CHCNT(TX_DMA, TX_CHANNEL)   = count;
    started_ms                      = get_tick_ms();
    row_active                      = true;
    /* Publish every pixel before handing the source buffer to DMA. */
    atomic_thread_fence(memory_order_release);
    TX_CTL = TX_CONFIG | DMA_CHXCTL_CHEN;
    SPI_CTL1(WM_LCD_SPI) |= SPI_CTL1_DMATEN;
    return true;
}

void DMA0_Channel4_IRQHandler(void)
{
    uint32_t flags = DMA_INTF(TX_DMA);
    if (flags & TX_FLAGS(DMA_FLAG_FTF | DMA_FLAG_ERR))
    {
        bool error = (flags & TX_FLAGS(DMA_FLAG_ERR)) || DMA_CHCNT(TX_DMA, TX_CHANNEL);
        release_row(error);
    }
}

bool spi_row_done(void)
{
    if (row_active && get_tick_ms() - started_ms >= ROW_TIMEOUT_MS)
    {
        /* Serialize timeout shutdown with this channel only. A completion
         * that preempted the deadline check already released the buffer. */
        NVIC_DisableIRQ(WM_LCD_SPI_DMA_IRQ);
        if (row_active)
        {
            release_row(true);
            NVIC_ClearPendingIRQ(WM_LCD_SPI_DMA_IRQ);
        }
        NVIC_EnableIRQ(WM_LCD_SPI_DMA_IRQ);
    }
    return !row_active;
}

bool spi_bus_idle(void)
{
    if (!spi_row_done())
    {
        return false;
    }
    /* FTF releases RAM while SPI can still have up to two words queued. */
    if (!word_finished())
    {
        if (get_tick_ms() - started_ms < ROW_TIMEOUT_MS)
        {
            return false;
        }
        reset_stalled_spi();
    }
    return true;
}

bool spi_transfer_failed(void)
{
    return failed;
}

// -----------------------------------------------------------------------------
// Peripheral helpers
// -----------------------------------------------------------------------------

static void configure_spi(void)
{
    /* Master transmit-only on PB15. No receive FIFO to drain during DMA.
     * APB1 runs at 36 MHz, yielding 18 MHz with the /2 prescaler. */
    spi_parameter_struct config = {
        .device_mode          = SPI_MASTER,
        .trans_mode           = SPI_TRANSMODE_BDTRANSMIT,
        .frame_size           = WM_LCD_SPI_FRAME_SIZE,
        .nss                  = SPI_NSS_SOFT,
        .endian               = SPI_ENDIAN_MSB,
        .clock_polarity_phase = WM_LCD_SPI_CLOCK_MODE,
        .prescale             = SPI_PSC_2,
    };
    spi_i2s_deinit(WM_LCD_SPI);
    spi_init(WM_LCD_SPI, &config);
    spi_enable(WM_LCD_SPI);
}

static void release_row(bool error)
{
    SPI_CTL1(WM_LCD_SPI) &= ~SPI_CTL1_DMATEN;
    TX_CTL           = 0;
    DMA_INTC(TX_DMA) = TX_FLAGS(DMA_FLAG_G);
    if (error)
    {
        failed = true;
    }
    row_active = false;
}

static bool word_finished(void)
{
    /* TBE means the transmit buffer can accept another word. The previous word may
     * still be shifting out, so also require the busy bit (TRANS) to be clear
     * before changing the LCD control pins. */
    return (SPI_STAT(WM_LCD_SPI) & (SPI_STAT_TBE | SPI_STAT_TRANS)) == SPI_STAT_TBE;
}

static void reset_stalled_spi(void)
{
    /* A stuck shifter cannot drain. Stop its clock before CS is released
     * and leave the renderer to retry with a fresh address window. */
    failed = true;
    configure_spi();
}
