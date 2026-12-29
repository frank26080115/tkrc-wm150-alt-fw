/* Run the application DMA interrupt and GD32 ADC setup against host registers. */

#include "middle/adc.h"
#include "sys_utils.h"
#include "wm_hardware.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

volatile uint32_t adc_registers[2][32], timer_registers[32];
unsigned irq_mask, irq_priority, irq_enabled, irq_pending;
uint32_t dma_flags, dma_remaining, dma_interrupts;
unsigned dma_enabled, dma_circular;

static bool adc_clock[2], dual;
static uint32_t previous_hz = UINT32_MAX;
static uint32_t tick, stuck_calibration[2], calibration_seen[2];
static uint32_t event_during_copy, event_during_callback;
static volatile uint16_t *buffer;
static unsigned half_words, half_transfers, scans, faults;
static bool stop_on_scan;
static uint16_t received[WM_FAST_DMA_WORDS];

void DMA0_Channel0_IRQHandler(void);
static void test_scan_order_and_transition(void);
static void test_bad_completions(void);
static void test_overrun(void);
static void test_calibration_timeout(void);
static void start(bool fast);
static void start_rate(uint32_t rate);
static void write_dma_word(unsigned index, uint32_t word);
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
    /* Exercise the real timer and both ADC rank tables, including a retry
     * and a return from the faster sequential acquisition window. */
    const uint32_t rates[] = {10000, 20000, 25000, 40000, 50000, 100000, 100000, 10000, 0};
    for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; ++i)
    {
        start_rate(rates[i]);
        interrupt(DMA_FLAG_HTF, half_transfers);
        assert(scans == 1 && !faults);
        adc_stop();
        check_stopped();
    }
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
    write_dma_word(0, 0x0FFF0000U);
    write_dma_word(1, 0x01230ABCU);
    assert(half_words == 30);
    interrupt(DMA_FLAG_HTF, half_transfers);
    assert(scans == 1 && received[0] == 0 && received[1] == 4095);
    assert(received[2] == 0xABC && received[3] == 0x123);
    assert(received[28] == 128 && received[29] == 129);
    interrupt(DMA_FLAG_FTF, 0);
    assert(scans == 2 && received[0] == 130 && received[1] == 131 && received[29] == 159);
    interrupt(DMA_FLAG_HTF, 1);
    interrupt(DMA_FLAG_FTF, 2 * half_transfers);
    interrupt(DMA_FLAG_HTF, 1);
    interrupt(DMA_FLAG_FTF, half_transfers + 1);
    assert(scans == 6 && !faults);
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
    interrupt(DMA_FLAG_HTF, half_transfers + 1);  /* Already writing that buffer. */
    assert(!scans && faults == 1);
    check_stopped();

    start(true);
    interrupt(DMA_FLAG_HTF, half_transfers);
    interrupt(DMA_FLAG_FTF, 2U * half_transfers + 1U);  /* Beyond the entire ring. */
    assert(scans == 1 && faults == 1);
    check_stopped();
    start(false);
    interrupt(DMA_FLAG_HTF, 5);
    interrupt(DMA_FLAG_FTF, 2);  /* Stale full. */
    assert(scans == 1 && faults == 1);
    check_stopped();

    start(true);
    write_dma_word(14, 0x10000000U);  /* Current out of range. */
    interrupt(DMA_FLAG_HTF, 2);
    assert(!scans && faults == 1);
    check_stopped();

    start(true);
    write_dma_word(29, 0x00001000U);  /* Voltage out of range. */
    interrupt(DMA_FLAG_HTF, half_transfers);
    interrupt(DMA_FLAG_FTF, half_transfers + 1U);
    assert(scans == 1 && faults == 1);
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
    stuck_calibration[0] = ADC_CTL1_RSTCLB;
    assert(!adc_start(0));
    assert(tick < 20U);
    check_stopped();
    stuck_calibration[0] = ADC_CTL1_CLB;
    assert(!adc_start(WM_FAST_DEFAULT_HZ));
    check_stopped();
    stuck_calibration[0] = 0;
    if (WM_FAST_DUAL_ADC)
    {
        /* A failed slave calibration must shut down the master as well. */
        stuck_calibration[1] = ADC_CTL1_RSTCLB;
        assert(!adc_start(WM_FAST_DEFAULT_HZ));
        check_stopped();
        stuck_calibration[1] = ADC_CTL1_CLB;
        assert(!adc_start(WM_FAST_DEFAULT_HZ));
        check_stopped();
        stuck_calibration[1] = 0;
    }
    previous_hz = UINT32_MAX;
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
    start_rate(fast ? WM_FAST_DEFAULT_HZ : 0U);
}

static void start_rate(uint32_t rate)
{
    bool fast = rate != 0;
    const unsigned full[] = {3, 4, 6, 7, 8};
    const unsigned pair[] = {4, 6};
    const unsigned *channels = fast ? pair : full;
    dual = fast && WM_FAST_DUAL_ADC;
    unsigned length = dual ? 1U : fast ? 2U : 5U;
    half_words = fast ? 30 : 5;
    half_transfers = dual ? 15 : half_words;
    stop_on_scan = false;
    scans = faults = event_during_copy = event_during_callback = 0;
    calibration_seen[0] = calibration_seen[1] = 0;
    dma_flags = DMA_FLAG_FTF | DMA_FLAG_ERR;
    irq_pending = 1;
    assert(adc_start(rate));
    assert(!scans && !faults && !irq_mask && !irq_pending && !dma_flags);
    assert(irq_enabled && irq_priority == 1 && dma_enabled && dma_circular);
    assert(dma_interrupts == (DMA_INT_HTF | DMA_INT_FTF | DMA_INT_ERR));
    uint32_t calibration = rate == previous_hz ? 0U : (ADC_CTL1_CLB | ADC_CTL1_RSTCLB);
    assert(calibration_seen[0] == calibration);
    assert(calibration_seen[1] == (dual ? calibration : 0U));
    previous_hz = rate;
    assert(ADC_CTL0(ADC0) == (dual ? ADC_DAUL_REGULAL_PARALLEL : ADC_CTL0_SM));
    uint32_t trigger = fast ? ADC0_1_EXTTRIG_REGULAR_T2_TRGO :
                       (ADC_CTL1_CTN | ADC_CTL1_SWRCST | ADC0_1_2_EXTTRIG_REGULAR_NONE);
    assert(ADC_CTL1(ADC0) == (ADC_CTL1_ADCON | ADC_CTL1_DMA | ADC_CTL1_ETERC | trigger));
    unsigned sample_time = ADC_SAMPLETIME_239POINT5;
    if (fast)
    {
        bool short_window = rate == 200000U || (rate == 100000U && !dual);
        sample_time = short_window ? ADC_SAMPLETIME_41POINT5 : ADC_SAMPLETIME_71POINT5;
        assert(TIMER_CTL0(TIMER2) == TIMER_CTL0_CEN && !TIMER_PSC(TIMER2));
        assert(TIMER_CTL1(TIMER2) == TIMER_TRI_OUT_SRC_O0CPRE);
        assert(TIMER_CHCTL0(TIMER2) == TIMER_OC_MODE_PWM1 && !TIMER_CHCTL2(TIMER2));
        assert(TIMER_CH0CV(TIMER2) == (TIMER_CAR(TIMER2) + 1U) / 2U);
        assert(TIMER_SWEVG(TIMER2) == TIMER_SWEVG_UPG && !TIMER_DMAINTEN(TIMER2));
        assert(TIMER_CAR(TIMER2) == 72000000U / rate - 1U);
        assert((TIMER_CAR(TIMER2) + 1U) * rate == 72000000U);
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
    if (dual)
    {
        assert(adc_clock[1] && ADC_CTL0(ADC1) == 0U);
        assert(ADC_CTL1(ADC1) == (ADC_CTL1_ADCON | ADC_CTL1_ETERC | ADC0_1_2_EXTTRIG_REGULAR_NONE));
        assert(ADC_RSQ0(ADC1) == 0U && ADC_RSQ2(ADC1) == 6U);
        assert(((ADC_SAMPT1(ADC1) >> (3U * 6U)) & 7U) == sample_time);
    }
    else
    {
        assert(!(ADC_CTL1(ADC1) & (ADC_CTL1_ADCON | ADC_CTL1_DMA)));
    }
    for (unsigned i = 0; i < 2U * half_words; ++i)
    {
        buffer[i] = 100U + i;
    }
}

static void write_dma_word(unsigned index, uint32_t word)
{
    /* Model the target's little-endian DMA writes to the halfword array. */
    buffer[2U * index] = (uint16_t)word;
    buffer[2U * index + 1U] = (uint16_t)(word >> 16);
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
    assert(!(ADC_CTL1(ADC1) & (ADC_CTL1_ADCON | ADC_CTL1_DMA)));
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
    assert(config->number == 2U * half_transfers && config->periph_addr == (uintptr_t)&ADC_RDATA(ADC0));
    assert(config->periph_width == (dual ? DMA_PERIPHERAL_WIDTH_32BIT : DMA_PERIPHERAL_WIDTH_16BIT));
    assert(config->memory_width == (dual ? DMA_MEMORY_WIDTH_32BIT : DMA_MEMORY_WIDTH_16BIT));
    assert(config->memory_addr % (dual ? 4U : 2U) == 0U);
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
    assert(clock == RCU_ADC0 || clock == RCU_TIMER2 || (WM_FAST_DUAL_ADC && clock == RCU_ADC1));
    if (clock != RCU_TIMER2)
    {
        adc_clock[clock == RCU_ADC1] = true;
    }
}

void timer_deinit(uint32_t timer)
{
    assert(timer == TIMER2 && !(ADC_CTL1(ADC0) & ADC_CTL1_ADCON));
    assert(!(ADC_CTL1(ADC1) & ADC_CTL1_ADCON));
    memset((void *)timer_registers, 0, sizeof timer_registers);
}

void rcu_periph_reset_enable(unsigned reset)
{
    assert(reset == RCU_ADC0RST || (WM_FAST_DUAL_ADC && reset == RCU_ADC1RST));
    unsigned bank = reset == RCU_ADC1RST;
    assert(adc_clock[bank]);
    for (unsigned i = 0; i < 32; ++i)
    {
        adc_registers[bank][i] = 0;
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
    assert(!irq_mask && !TIMER_CTL0(TIMER2));
    for (unsigned i = 0; i < 2; ++i)
    {
        unsigned adc = i ? ADC1 : ADC0;
        uint32_t pending = ADC_CTL1(adc) & (ADC_CTL1_RSTCLB | ADC_CTL1_CLB);
        assert(!pending || (adc_clock[i] && (ADC_CTL1(adc) & ADC_CTL1_ADCON)));
        calibration_seen[i] |= pending;
        ADC_CTL1(adc) &= ~(pending & ~stuck_calibration[i]);
    }
    return tick++;
}

void delay_ms(uint32_t ms)
{
    assert(!irq_mask && (ADC_CTL1(ADC0) & ADC_CTL1_ADCON));
    tick += ms;
}
