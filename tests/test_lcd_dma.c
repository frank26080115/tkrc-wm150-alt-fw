/* Exercise the real SPI setup, LCD window and DMA interrupt with fake MMIO. */

#include "screen/drawing.h"
#include "screen/lcd.h"
#include "middle/spi.h"
#include "screen/splash_decoder.h"
#include "sys_utils.h"
#include "version.h"
#include "wm_hardware.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Host bus and function prototypes
// -----------------------------------------------------------------------------

#define REG(address) registers[(address) / 4U]
#define CH4(flags) DMA_FLAG_ADD((flags), DMA_CH4)
#define SPI_STATUS REG(SPI1 + 8U)

static uint32_t registers[0x620U / 4U];
static uint16_t rows[2][WM_LCD_WIDTH];
static uint32_t now;
static unsigned resets, releases, words, busy_reads;
static uint16_t window[7];
static bool command_pending, selected, data, spi_clock, dma_clock, irq_enabled;

void DMA0_Channel4_IRQHandler(void);
static void test_setup(void);
static void test_window_and_rows(void);
static void test_dma_errors(void);
static void test_timeout(void);
static void test_cancel_and_bounds(void);
static void begin(unsigned x, unsigned y, unsigned width, unsigned height);
static void interrupt(uint32_t flags, unsigned remaining);
static void check_row(const uint16_t *row, unsigned width);
static void commit_writes(void);

// -----------------------------------------------------------------------------
// Target behavior
// -----------------------------------------------------------------------------

int main(void)
{
    test_setup();
    test_window_and_rows();
    test_dma_errors();
    test_timeout();
    test_cancel_and_bounds();
    puts("WM150 LCD DMA and SPI drain tests passed");
    return 0;
}

static void test_setup(void)
{
    /* The ADC already owns channel zero and may have a pending half-scan. */
    REG(DMA0) = DMA_FLAG_HTF | CH4(DMA_FLAG_FTF | DMA_FLAG_ERR);
    REG(DMA0 + 8U) = 0x3DAB;
    setup_display_spi1();
    assert(irq_enabled && spi_clock && dma_clock && resets == 1);
    assert(SPI_CTL0(SPI1) == (SPI_CTL0_SPIEN | SPI_CTL0_MSTMOD | SPI_CTL0_SWNSS |
                             SPI_CTL0_SWNSSEN | SPI_CTL0_FF16 | SPI_CTL0_CKPL |
                             SPI_CTL0_CKPH | SPI_CTL0_BDEN | SPI_CTL0_BDOEN));
    assert(!SPI_CTL1(SPI1) && !DMA_CH4CTL(DMA0));
    assert(DMA_CH4PADDR(DMA0) == (uint32_t)(uintptr_t)&REG(SPI1 + 12U));
    assert(DMA_INTF(DMA0) == DMA_FLAG_HTF);
}

static void test_window_and_rows(void)
{
    begin(57, 101, 263, 2);
    unsigned start = releases;
    lcd_send_row(rows[0], 263);
    check_row(rows[0], 263);
    DMA0_Channel4_IRQHandler(); /* Spurious pending vector, no row event. */
    assert(!lcd_row_done() && !lcd_end_rect());
    interrupt(DMA_FLAG_FTF, 0);
    assert(lcd_row_done() && !lcd_transfer_failed());

    /* The next row can queue behind the previous row's final SPI word. */
    SPI_STATUS = SPI_STAT_TRANS;
    lcd_send_row(rows[1], 263);
    check_row(rows[1], 263);
    interrupt(DMA_FLAG_FTF, 0);
    assert(lcd_row_done());
    assert(!lcd_end_rect() && selected);
    SPI_STATUS = SPI_STAT_TBE | SPI_STAT_TRANS;
    assert(!lcd_end_rect() && selected);
    SPI_STATUS = SPI_STAT_TBE;
    assert(lcd_end_rect() && !lcd_transfer_failed());
    commit_writes();
    assert(!selected && releases == start + 1 && words == 7);
    assert(lcd_end_rect());
}

static void test_dma_errors(void)
{
    const uint32_t flags[] = {DMA_FLAG_ERR, DMA_FLAG_FTF | DMA_FLAG_ERR, DMA_FLAG_FTF};
    for (unsigned i = 0; i < 3; ++i)
    {
        begin(0, 0, 320, 240);
        lcd_send_row(rows[0], 320);
        check_row(rows[0], 320);
        SPI_STATUS = SPI_STAT_TRANS;
        interrupt(flags[i], 1);
        assert(lcd_row_done() && lcd_transfer_failed());
        lcd_send_row(rows[1], 320);
        assert(!DMA_CH4CTL(DMA0) && !lcd_end_rect() && selected);
        SPI_STATUS = SPI_STAT_TBE;
        assert(lcd_end_rect() && lcd_transfer_failed());
    }
}

static void test_timeout(void)
{
    now = UINT32_MAX - 2U;
    begin(0, 0, 320, 240);
    lcd_send_row(rows[0], 320);
    now += 4;
    assert(!lcd_end_rect() && !lcd_transfer_failed());
    ++now;
    assert(lcd_row_done() && lcd_transfer_failed() && lcd_end_rect());
    assert(!DMA_CH4CTL(DMA0) && !SPI_CTL1(SPI1) && irq_enabled);

    /* Delayed foreground polling after an IRQ must not look like a timeout. */
    begin(319, 239, 1, 1);
    lcd_send_row(rows[0], 1);
    interrupt(DMA_FLAG_FTF, 0);
    now += 135;
    assert(lcd_end_rect() && !lcd_transfer_failed());

    /* Stuck shifter requires a peripheral reset before releasing CS. */
    begin(319, 239, 1, 1);
    lcd_send_row(rows[1], 1);
    interrupt(DMA_FLAG_FTF, 0);
    SPI_STATUS = SPI_STAT_TRANS;
    assert(!lcd_end_rect());
    now += 5;
    assert(lcd_end_rect() && lcd_transfer_failed() && resets == 2);
    assert(SPI_CTL0(SPI1) & SPI_CTL0_SPIEN);
}

static void test_cancel_and_bounds(void)
{
    lcd_begin_rect(0, 0, 0, 10);
    assert(lcd_transfer_failed() && lcd_end_rect());
    lcd_begin_rect(0, 239, 1, 2);
    assert(lcd_transfer_failed() && lcd_end_rect());
    lcd_begin_rect(UINT32_MAX, 0, 1, 1);
    assert(lcd_transfer_failed() && lcd_end_rect());
    begin(0, 100, 320, 1);
    lcd_send_row(rows[0], 321);
    assert(lcd_transfer_failed() && lcd_end_rect());
    begin(0, 0, 320, 240);
    lcd_send_row(rows[0], 320);
    lcd_send_row(rows[1], 320);
    check_row(rows[0], 320);
    assert(lcd_transfer_failed());
    interrupt(DMA_FLAG_FTF, 0);
    assert(lcd_end_rect());
    begin(0, 0, 320, 240);
    lcd_send_row(rows[0], 320);
    interrupt(DMA_FLAG_FTF, 0);
    assert(lcd_end_rect() && !lcd_transfer_failed()); /* Cancel unsent rows. */
    assert(DMA_CH0CTL(DMA0) == 0x3DAB && DMA_INTF(DMA0) == DMA_FLAG_HTF);
}

// -----------------------------------------------------------------------------
// Window and transfer observation
// -----------------------------------------------------------------------------

static void begin(unsigned x, unsigned y, unsigned width, unsigned height)
{
    uint16_t expected[] = {0x2A, x, x + width - 1U, 0x2B, y, y + height - 1U, 0x2C};
    words = 0;
    lcd_begin_rect(x, y, width, height);
    commit_writes();
    assert(!lcd_transfer_failed() && selected && data && words == 7);
    assert(memcmp(window, expected, sizeof expected) == 0);
}

static void interrupt(uint32_t flags, unsigned remaining)
{
    assert(irq_enabled && selected);
    DMA_INTF(DMA0) |= CH4(flags);
    DMA_CH4CNT(DMA0) = remaining;
    DMA0_Channel4_IRQHandler();
    assert(!DMA_CH4CTL(DMA0) && !SPI_CTL1(SPI1) && selected);
    assert(DMA_INTF(DMA0) == DMA_FLAG_HTF);
}

static void check_row(const uint16_t *row, unsigned width)
{
    assert(!lcd_row_done() && selected && data);
    assert(DMA_CH4CTL(DMA0) == (DMA_CHXCTL_CHEN | DMA_CHXCTL_DIR | DMA_CHXCTL_MNAGA |
                              DMA_INT_ERR | DMA_INT_FTF | DMA_MEMORY_WIDTH_16BIT |
                              DMA_PERIPHERAL_WIDTH_16BIT | DMA_PRIORITY_MEDIUM));
    assert(DMA_CH4MADDR(DMA0) == (uint32_t)(uintptr_t)row);
    assert(DMA_CH4CNT(DMA0) == width && SPI_CTL1(SPI1) == SPI_CTL1_DMATEN);
}

// -----------------------------------------------------------------------------
// Simulated GD32 registers
// -----------------------------------------------------------------------------

volatile uint32_t *mock_reg(unsigned addr)
{
    assert(addr < sizeof registers && addr % 4 == 0);
    commit_writes();
    if (addr == SPI1 + 12U && irq_enabled)
    {
        assert(selected && words < 7 && SPI_STATUS == SPI_STAT_TBE);
        assert(data == (words != 0 && words != 3 && words != 6));
        command_pending = true;
    }
    if (addr == SPI1 + 8U && busy_reads && --busy_reads == 0)
    {
        SPI_STATUS = SPI_STAT_TBE;
    }
    return &REG(addr);
}

static void commit_writes(void)
{
    uint32_t clear = REG(GPIOB + 0x14U), set = REG(GPIOB + 0x10U);
    REG(GPIOB + 0x14U) = REG(GPIOB + 0x10U) = 0;
    if (clear & GPIO_PIN_12)
    {
        assert(!selected);
        selected = true;
    }
    if (set & GPIO_PIN_12)
    {
        assert(selected && SPI_STATUS == SPI_STAT_TBE && !busy_reads);
        selected = false;
        ++releases;
    }
    if ((set | clear) & GPIO_PIN_2)
    {
        data = (set & GPIO_PIN_2) != 0;
    }
    if (REG(DMA0 + 4U))
    {
        assert(REG(DMA0 + 4U) == CH4(DMA_FLAG_G));
        REG(DMA0) &= ~CH4(15U);
        REG(DMA0 + 4U) = 0;
    }
    if (command_pending)
    {
        window[words++] = REG(SPI1 + 12U);
        command_pending = false;
        SPI_STATUS = SPI_STAT_TRANS | SPI_STAT_TBE;
        busy_reads = 3;
    }
}

void rcu_periph_clock_enable(unsigned clock)
{
    assert(clock == RCU_DMA0 || clock == RCU_SPI1);
    if (clock == RCU_DMA0)
    {
        dma_clock = true;
    }
    else
    {
        spi_clock = true;
    }
}

void rcu_periph_reset_enable(unsigned reset)
{
    assert(reset == RCU_SPI1RST && spi_clock);
    ++resets;
    memset(registers, 0, 0x24);
}

void rcu_periph_reset_disable(unsigned reset)
{
    assert(reset == RCU_SPI1RST);
    SPI_STATUS = SPI_STAT_TBE;
}

void gpio_init(uint32_t port, uint32_t mode, uint32_t speed, uint32_t pins)
{
    assert(port == GPIOB && speed == GPIO_OSPEED_50MHZ);
    assert(mode == (pins == GPIO_PIN_14 ? GPIO_MODE_IN_FLOATING : GPIO_MODE_AF_PP));
    assert(pins == GPIO_PIN_14 || pins == (GPIO_PIN_13 | GPIO_PIN_15));
}

void NVIC_SetPriority(unsigned irq, unsigned priority)
{
    assert(irq == DMA0_Channel4_IRQn && priority == 3);
}

void NVIC_EnableIRQ(unsigned irq)
{
    assert(dma_clock && irq == DMA0_Channel4_IRQn);
    irq_enabled = true;
}

void NVIC_DisableIRQ(unsigned irq)
{
    assert(irq == DMA0_Channel4_IRQn);
    irq_enabled = false;
}

void NVIC_ClearPendingIRQ(unsigned irq) { assert(irq == DMA0_Channel4_IRQn); }
uint32_t rcu_clock_freq_get(unsigned clock) { (void)clock; return 72000000; }
uint32_t get_tick_ms(void) { return now; }

// -----------------------------------------------------------------------------
// Unused boot presentation dependencies
// -----------------------------------------------------------------------------

const char firmware_version[] = "v2.0";
const wm_bitmap_font_t wm_unscii_8 = {0};
uint32_t ui_random(void) { return 0; }
void delay_ms(uint32_t ms) { (void)ms; }

bool splash_decode(const wm_splash_asset_t *asset, splash_row_writer_t callback)
{
    (void)asset;
    (void)callback;
    return false;
}

void lcd_draw_unscii(int x, int y, const char *text, uint16_t color, uint16_t background)
{
    (void)x;
    (void)y;
    (void)text;
    (void)color;
    (void)background;
    assert(false);
}

void lcd_fill_rect(int x0, int y0, int x1, int y1, uint16_t color)
{
    (void)x0;
    (void)y0;
    (void)x1;
    (void)y1;
    (void)color;
    assert(false);
}
