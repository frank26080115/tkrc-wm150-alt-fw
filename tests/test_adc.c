/* Run the application DMA interrupt and GD32 ADC setup against host registers. */

#include "middle/adc.h"
#include "sys_utils.h"
#include "wm_hardware.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

volatile uint32_t adc_registers[32], timer_registers[32];
unsigned irq_mask, irq_priority, irq_enabled, irq_pending;
uint32_t dma_flags, dma_remaining, dma_interrupts;
unsigned dma_enabled, dma_circular;

static unsigned previous_length;
static uint32_t tick, stuck_calibration, calibration_seen;
static uint32_t event_during_copy, event_during_callback;
static volatile uint16_t *buffer;
static unsigned length, half_words, scans, faults;
static bool stop_on_scan;
static uint16_t received[WM_FAST_DMA_WORDS];

void DMA0_Channel0_IRQHandler(void);
static void test_scan_order_and_transition(void);
static void test_bad_completions(void);
static void test_overrun(void);
static void test_calibration_timeout(void);
static void start(bool fast);
static void interrupt(uint32_t flags, unsigned remaining);
static void check_stopped(void);

// -----------------------------------------------------------------------------
// Scan and failure cases
// -----------------------------------------------------------------------------

int main(void)
{
    test_scan_order_and_transition();
    test_bad_completions();
    test_overrun();
    test_calibration_timeout();
    puts("WM150 ADC scan, DMA interrupt and restart tests passed");
    return 0;
}

static void test_scan_order_and_transition(void)
{
    start(false);
    interrupt(0, 9);
    assert(!scans && !faults);
    interrupt(DMA_FLAG_HTF, 5);
    assert(scans == 1 && received[0] == 100 && received[4] == 104);
    interrupt(DMA_FLAG_FTF, 9);
    assert(scans == 2 && received[0] == 105 && received[4] == 109);

    /* A full scan can be the final one before a save or table switch. */
    stop_on_scan = true;
    buffer[0] = 4095;
    interrupt(DMA_FLAG_HTF, 1);
    assert(scans == 3 && received[0] == 4095 && !faults);
    check_stopped();
    interrupt(DMA_FLAG_FTF, 10);
    assert(scans == 3 && !faults);

    start(true);
    buffer[0] = 0;
    buffer[1] = 4095;
    assert(half_words == 30);
    interrupt(DMA_FLAG_HTF, half_words);
    assert(scans == 1 && received[0] == 0 && received[1] == 4095);
    assert(received[28] == 128 && received[29] == 129);
    interrupt(DMA_FLAG_FTF, 0);
    assert(scans == 2 && received[0] == 130 && received[1] == 131 && received[29] == 159);
    interrupt(DMA_FLAG_HTF, 1);
    interrupt(DMA_FLAG_FTF, 2 * half_words);
    assert(scans == 4 && !faults);
    adc_stop();
    check_stopped();
}

static void test_bad_completions(void)
{
    static const uint32_t invalid[] = {
        DMA_FLAG_ERR, DMA_FLAG_ERR | DMA_FLAG_HTF, DMA_FLAG_HTF | DMA_FLAG_FTF, DMA_FLAG_FTF
    };
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i)
    {
        start(false);
        interrupt(invalid[i], 5);
        assert(!scans && faults == 1);
        check_stopped();
    }
    start(true);
    interrupt(DMA_FLAG_HTF, 2);
    interrupt(DMA_FLAG_HTF, 2);
    assert(scans == 1 && faults == 1);
    check_stopped();

    start(true);
    interrupt(DMA_FLAG_HTF, half_words + 1);  /* Already writing that buffer. */
    assert(!scans && faults == 1);
    check_stopped();
    start(false);
    interrupt(DMA_FLAG_HTF, 5);
    interrupt(DMA_FLAG_FTF, 2);  /* Stale full. */
    assert(scans == 1 && faults == 1);
    check_stopped();

    start(true);
    buffer[half_words - 1] = 4096;
    interrupt(DMA_FLAG_HTF, 2);
    assert(!scans && faults == 1);
    check_stopped();
}

static void test_overrun(void)
{
    start(true);
    event_during_copy = DMA_FLAG_FTF;
    interrupt(DMA_FLAG_HTF, 1);
    assert(!scans && faults == 1);
    check_stopped();

    start(false);
    event_during_callback = DMA_FLAG_FTF;
    interrupt(DMA_FLAG_HTF, 1);
    assert(scans == 1 && faults == 1);
    check_stopped();

    start(true);
    event_during_callback = DMA_FLAG_ERR;
    interrupt(DMA_FLAG_HTF, 2);
    assert(scans == 1 && faults == 1);
    check_stopped();
}

static void test_calibration_timeout(void)
{
    tick = UINT32_MAX - 4U;
    stuck_calibration = ADC_CTL1_RSTCLB;
    assert(!adc_start(false));
    assert(tick < 20U);
    check_stopped();
    stuck_calibration = ADC_CTL1_CLB;
    assert(!adc_start(true));
    check_stopped();
    stuck_calibration = 0;
    previous_length = 0;
    start(true);
    interrupt(DMA_FLAG_HTF, 2);
    assert(scans == 1 && !faults);
    adc_stop();
    check_stopped();
}

// -----------------------------------------------------------------------------
// Peripheral state and runtime callbacks
// -----------------------------------------------------------------------------

static void start(bool fast)
{
    const unsigned full[] = {3, 4, 6, 7, 8};
    const unsigned pair[] = {4, 6};
    const unsigned *channels = fast ? pair : full;
    length = fast ? 2 : 5;
    half_words = fast ? 30 : 5;
    stop_on_scan = false;
    scans = faults = event_during_copy = event_during_callback = calibration_seen = 0;
    dma_flags = DMA_FLAG_FTF | DMA_FLAG_ERR;
    irq_pending = 1;
    assert(adc_start(fast));
    assert(!scans && !faults && !irq_mask && !irq_pending && !dma_flags);
    assert(irq_enabled && irq_priority == 1 && dma_enabled && dma_circular);
    assert(dma_interrupts == (DMA_INT_HTF | DMA_INT_FTF | DMA_INT_ERR));
    assert(calibration_seen == (length == previous_length ? 0U : (ADC_CTL1_CLB | ADC_CTL1_RSTCLB)));
    previous_length = length;
    assert(ADC_CTL0(ADC0) == ADC_CTL0_SM);
    uint32_t trigger = fast ? ADC0_1_EXTTRIG_REGULAR_T2_TRGO :
                       (ADC_CTL1_CTN | ADC_CTL1_SWRCST | ADC0_1_2_EXTTRIG_REGULAR_NONE);
    assert(ADC_CTL1(ADC0) == (ADC_CTL1_ADCON | ADC_CTL1_DMA | ADC_CTL1_ETERC | trigger));
    unsigned sample_time = ADC_SAMPLETIME_239POINT5;
    if (fast)
    {
        sample_time = WM_FAST_100KHZ ? ADC_SAMPLETIME_41POINT5 : ADC_SAMPLETIME_71POINT5;
        assert(TIMER_CTL0(TIMER2) == TIMER_CTL0_CEN && !TIMER_PSC(TIMER2));
        assert(TIMER_CTL1(TIMER2) == TIMER_TRI_OUT_SRC_O0CPRE);
        assert(TIMER_CHCTL0(TIMER2) == TIMER_OC_MODE_PWM1 && !TIMER_CHCTL2(TIMER2));
        assert(TIMER_CH0CV(TIMER2) == (TIMER_CAR(TIMER2) + 1U) / 2U);
        assert(TIMER_SWEVG(TIMER2) == TIMER_SWEVG_UPG && !TIMER_DMAINTEN(TIMER2));
        assert(TIMER_CAR(TIMER2) == (WM_FAST_100KHZ ? 719U : 1439U));
        assert(72000000U / (TIMER_CAR(TIMER2) + 1U) == (WM_FAST_100KHZ ? 100000U : 50000U));
    }
    else
    {
        assert(!TIMER_CTL0(TIMER2));
    }
    assert(ADC_RSQ0(ADC0) == ((length - 1U) << 20));
    for (unsigned i = 0; i < length; ++i)
    {
        assert(((ADC_RSQ2(ADC0) >> (5U * i)) & 31U) == channels[i]);
        assert(((ADC_SAMPT1(ADC0) >> (3U * channels[i])) & 7U) == sample_time);
    }
    for (unsigned i = 0; i < 2U * half_words; ++i)
    {
        buffer[i] = 100U + i;
    }
}

static void interrupt(uint32_t flags, unsigned remaining)
{
    dma_flags = flags;
    dma_remaining = remaining;
    DMA0_Channel0_IRQHandler();
    assert(!irq_mask);
    assert(!irq_enabled || !dma_flags);
}

static void check_stopped(void)
{
    assert(!TIMER_CTL0(TIMER2));
    assert(!irq_enabled && !irq_pending && !dma_interrupts && !dma_enabled && !dma_flags);
    assert(!(ADC_CTL1(ADC0) & (ADC_CTL1_ADCON | ADC_CTL1_DMA)));
}

void runtime_scan_isr(const uint16_t *scan, unsigned count)
{
    assert(irq_mask && count == half_words && !dma_flags);
    assert(scan != buffer && scan != buffer + half_words);
    memcpy(received, scan, count * sizeof *scan);
    ++scans;
    dma_flags = event_during_callback;
    if (stop_on_scan)
    {
        adc_stop();
    }
}

void runtime_adc_fault_isr(void)
{
    assert(irq_mask);
    ++faults;
    adc_stop();
}

// -----------------------------------------------------------------------------
// Hardware substitutes
// -----------------------------------------------------------------------------

void dma_deinit(unsigned periph, unsigned channel)
{
    assert(periph == DMA0 && channel == DMA_CH0);
    assert(!dma_enabled && !dma_interrupts && !dma_flags && !irq_enabled && !irq_pending);
    dma_circular = 0;
}

void dma_init(unsigned periph, unsigned channel, dma_parameter_struct *config)
{
    assert(periph == DMA0 && channel == DMA_CH0);
    assert(!TIMER_CTL0(TIMER2));
    assert(config->number == 2U * half_words && config->periph_addr == (uintptr_t)&ADC_RDATA(ADC0));
    assert(config->periph_width == DMA_PERIPHERAL_WIDTH_16BIT);
    assert(config->memory_width == DMA_MEMORY_WIDTH_16BIT);
    assert(config->memory_inc == DMA_MEMORY_INCREASE_ENABLE);
    assert(config->periph_inc == DMA_PERIPH_INCREASE_DISABLE);
    assert(config->direction == DMA_PERIPHERAL_TO_MEMORY);
    buffer = (volatile uint16_t *)config->memory_addr;
}

void dma_interrupt_flag_clear(unsigned periph, unsigned channel, uint32_t flags)
{
    assert(periph == DMA0 && channel == DMA_CH0);
    dma_flags = flags == DMA_FLAG_G ? 0U : (dma_flags & ~flags) | event_during_copy;
}

void rcu_periph_clock_enable(unsigned clock)
{
    assert(clock == RCU_ADC0 || clock == RCU_TIMER2);
}

void timer_deinit(uint32_t timer)
{
    assert(timer == TIMER2 && !(ADC_CTL1(ADC0) & ADC_CTL1_ADCON));
    memset((void *)timer_registers, 0, sizeof timer_registers);
}

void rcu_periph_reset_enable(unsigned reset)
{
    assert(reset == RCU_ADC0RST);
    for (unsigned i = 0; i < 32; ++i)
    {
        adc_registers[i] = 0;
    }
}

void gpio_init(uint32_t port, uint32_t mode, uint32_t speed, uint32_t pins)
{
    assert(mode == GPIO_MODE_AIN && speed == GPIO_OSPEED_50MHZ);
    assert((port == GPIOA && pins == (BIT(3) | BIT(4) | BIT(6) | BIT(7))) ||
           (port == GPIOB && pins == BIT(0)));
}

uint32_t get_tick_ms(void)
{
    assert(!irq_mask);
    calibration_seen |= ADC_CTL1(ADC0) & (ADC_CTL1_RSTCLB | ADC_CTL1_CLB);
    ADC_CTL1(ADC0) &= ~(calibration_seen & ~stuck_calibration);
    return tick++;
}

void delay_ms(uint32_t ms)
{
    assert(!irq_mask && (ADC_CTL1(ADC0) & ADC_CTL1_ADCON));
    tick += ms;
}
