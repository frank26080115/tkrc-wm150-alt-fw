/* ADC0 scans into alternating DMA halves. TIMER2 paces PC STREAM MODE. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "middle/adc.h"

#include "sys_utils.h"
#include "wm_hardware.h"

// -----------------------------------------------------------------------------
// Configuration and storage
// -----------------------------------------------------------------------------

#define ADC_TIMEOUT_MS  11U
#define DMA_INTERRUPTS  (DMA_INT_HTF | DMA_INT_FTF | DMA_INT_ERR)
#define DMA_EVENTS      (DMA_FLAG_HTF | DMA_FLAG_FTF | DMA_FLAG_ERR)

/* The interrupt takes a single snapshot of the channel zero status bits. */
_Static_assert(WM_ADC_DMA_CHANNEL == DMA_CH0, "DMA interrupt flag position");

static const uint8_t full_channels[WM_ADC_SCAN_LENGTH] = {
    [WM_RANK_AUX] = WM_AUX_SENSE_ADC_CHANNEL,
    [WM_RANK_VOLTAGE] = WM_VOLTAGE_SENSE_ADC_CHANNEL,
    [WM_RANK_CURRENT] = WM_CURRENT_SENSE_ADC_CHANNEL,
    [WM_RANK_UNKNOWN] = WM_UNKNOWN_SENSE_ADC_CHANNEL,
    [WM_RANK_KNOB] = WM_PULSE_CONTROL_ADC_CHANNEL
};
static const uint8_t fast_channels[] = {
    WM_VOLTAGE_SENSE_ADC_CHANNEL, WM_CURRENT_SENSE_ADC_CHANNEL
};

_Static_assert(WM_FAST_DMA_WORDS >= WM_ADC_SCAN_LENGTH, "DMA half must fit both tables");
static volatile uint16_t samples[2U * WM_FAST_DMA_WORDS];
static volatile unsigned active_count;
static unsigned configured_count;
static volatile uint32_t expected_event;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static bool deliver_scan(unsigned count, uint32_t event);
static void setup_fast_timer(void);
static void setup_adc_dma(unsigned count);
static bool adc_run_calibration(void);
static bool wait_for_calibration(uint32_t mask);

// -----------------------------------------------------------------------------
// Scan setup and shutdown
// -----------------------------------------------------------------------------

bool adc_start(bool fast)
{
    const uint8_t *channels = fast ? fast_channels : full_channels;
    unsigned count = fast ? sizeof fast_channels : sizeof full_channels;

    rcu_periph_clock_enable(RCU_ADC0);
    adc_stop();
    if (fast)
    {
        setup_fast_timer();
    }
    /* ADC disable stops conversion but retains the sequence and calibration.
     * Re-arm DMA from rank one after a save without resetting ADC0. */
    if (configured_count == count)
    {
        adc_enable(WM_ADC_PERIPH);
        delay_ms(1);
    }
    else
    {
        configured_count = 0;
        gpio_init(GPIOA, GPIO_MODE_AIN, GPIO_OSPEED_50MHZ,
                  WM_AUX_SENSE_PIN | WM_VOLTAGE_SENSE_PIN | WM_CURRENT_SENSE_PIN | WM_UNKNOWN_SENSE_PIN);
        gpio_init(WM_PULSE_CONTROL_PORT, GPIO_MODE_AIN, GPIO_OSPEED_50MHZ, WM_PULSE_CONTROL_PIN);
        adc_deinit(WM_ADC_PERIPH);
        adc_mode_config(ADC_MODE_FREE);
        adc_special_function_config(WM_ADC_PERIPH, ADC_SCAN_MODE, ENABLE);
        adc_special_function_config(WM_ADC_PERIPH, ADC_CONTINUOUS_MODE, fast ? DISABLE : ENABLE);
        adc_data_alignment_config(WM_ADC_PERIPH, ADC_DATAALIGN_RIGHT);
        adc_channel_length_config(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL, count);
        for (unsigned i = 0; i < count; ++i)
        {
            adc_regular_channel_config(WM_ADC_PERIPH, i, channels[i],
                                       fast ? WM_FAST_SAMPLE_TIME : WM_ADC_SAMPLE_TIME);
        }
        adc_external_trigger_source_config(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL,
                                           fast ? ADC0_1_EXTTRIG_REGULAR_T2_TRGO :
                                                  ADC0_1_2_EXTTRIG_REGULAR_NONE);
        adc_external_trigger_config(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL, ENABLE);
        if (!adc_run_calibration())
        {
            adc_stop();
            return false;
        }
        configured_count = count;
    }

    unsigned half_words = fast ? WM_FAST_DMA_WORDS : count;
    setup_adc_dma(half_words);
    expected_event = DMA_FLAG_HTF;
    active_count = half_words;
    NVIC_SetPriority(WM_ADC_DMA_IRQ, 1U);
    NVIC_ClearPendingIRQ(WM_ADC_DMA_IRQ);
    NVIC_EnableIRQ(WM_ADC_DMA_IRQ);
    dma_channel_enable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    adc_dma_mode_enable(WM_ADC_PERIPH);
    if (fast)
    {
        /* One PA4/PA6 sequence per rising TRGO edge. Start only after DMA. */
        TIMER_CTL0(WM_FAST_TIMER) = TIMER_CTL0_CEN;
    }
    else
    {
        adc_software_trigger_enable(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL);
    }
    return true;
}

void adc_stop(void)
{
    NVIC_DisableIRQ(WM_ADC_DMA_IRQ);
    if (active_count == WM_FAST_DMA_WORDS)
    {
        TIMER_CTL0(WM_FAST_TIMER) = 0;
    }
    active_count = 0U;
    adc_disable(WM_ADC_PERIPH);
    adc_dma_mode_disable(WM_ADC_PERIPH);
    dma_channel_disable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    dma_interrupt_disable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, DMA_INTERRUPTS);
    dma_interrupt_flag_clear(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, DMA_FLAG_G);
    NVIC_ClearPendingIRQ(WM_ADC_DMA_IRQ);
}

// -----------------------------------------------------------------------------
// DMA completion
// -----------------------------------------------------------------------------

void DMA0_Channel0_IRQHandler(void)
{
    /* Serialize with the higher-priority SysTick watchdog through publication.
     * A pending vector alone after shutdown never represents a new scan. */
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    unsigned count = active_count;
    uint32_t event = DMA_INTF(WM_ADC_DMA_PERIPH) & DMA_EVENTS;
    if (count && event && !deliver_scan(count, event))
    {
        runtime_adc_fault_isr();
    }
    __set_PRIMASK(mask);
}

static bool deliver_scan(unsigned count, uint32_t event)
{
    /* Any error, both completions together or an unexpected half means
     * we cannot establish which scan is next. Check the live write position
     * as well. At full transfer the count may read zero before reloading. */
    uint32_t remaining = DMA_CHCNT(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    bool first = event == DMA_FLAG_HTF;
    if (event != expected_event || remaining > 2U * count ||
        first != (remaining > 0U && remaining <= count))
    {
        return false;
    }
    dma_interrupt_flag_clear(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, event);

    uint16_t scan[WM_FAST_DMA_WORDS];
    unsigned offset = first ? 0U : count;
    for (unsigned i = 0; i < count; ++i)
    {
        scan[i] = samples[offset + i];
        if (scan[i] > WM_ADC_FULL_SCALE)
        {
            return false;
        }
    }
    /* DMA keeps running with CPU interrupts masked. Never hand the runtime
     * a possibly overwritten half, even when the next IRQ is still pending. */
    if (DMA_INTF(WM_ADC_DMA_PERIPH) & DMA_EVENTS)
    {
        return false;
    }
    expected_event = first ? DMA_FLAG_FTF : DMA_FLAG_HTF;
    runtime_scan_isr(scan, count);
    /* An intentional stop at this boundary discards all following data. */
    return !active_count || !(DMA_INTF(WM_ADC_DMA_PERIPH) & DMA_EVENTS);
}

// -----------------------------------------------------------------------------
// Supporting functions
// -----------------------------------------------------------------------------

static void setup_fast_timer(void)
{
    rcu_periph_clock_enable(RCU_TIMER2);
    timer_deinit(WM_FAST_TIMER);
    TIMER_PSC(WM_FAST_TIMER) = 0;
    TIMER_CAR(WM_FAST_TIMER) = WM_FAST_TIMER_RELOAD;
    /* On the WM150 the short update TRGO left ADC0 idle. Use the internal
     * CH0 reference instead. PWM1 starts low and rises halfway through
     * each period. Keep the output gate closed because PA6 is an ADC pin. */
    TIMER_CH0CV(WM_FAST_TIMER) = (WM_FAST_TIMER_RELOAD + 1U) / 2U;
    TIMER_CHCTL0(WM_FAST_TIMER) = TIMER_OC_MODE_PWM1;
    TIMER_SWEVG(WM_FAST_TIMER) = TIMER_SWEVG_UPG;
    TIMER_INTF(WM_FAST_TIMER) = 0;
    TIMER_CTL1(WM_FAST_TIMER) = TIMER_TRI_OUT_SRC_O0CPRE;
}

static void setup_adc_dma(unsigned count)
{
    dma_parameter_struct config = {
        .periph_addr = (uintptr_t)&ADC_RDATA(WM_ADC_PERIPH),
        .periph_width = DMA_PERIPHERAL_WIDTH_16BIT,
        .periph_inc = DMA_PERIPH_INCREASE_DISABLE,
        .memory_addr = (uintptr_t)samples,
        .memory_width = DMA_MEMORY_WIDTH_16BIT,
        .memory_inc = DMA_MEMORY_INCREASE_ENABLE,
        .number = 2U * count,
        .direction = DMA_PERIPHERAL_TO_MEMORY,
        .priority = DMA_PRIORITY_ULTRA_HIGH
    };
    dma_deinit(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    dma_init(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, &config);
    dma_circulation_enable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    dma_interrupt_enable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, DMA_INTERRUPTS);
}

static bool adc_run_calibration(void)
{
    adc_enable(WM_ADC_PERIPH);
    delay_ms(1);
    /* Keep the stock timeouts. The SDK's combined helper waits forever. */
    ADC_CTL1(WM_ADC_PERIPH) |= ADC_CTL1_RSTCLB;
    if (!wait_for_calibration(ADC_CTL1_RSTCLB))
    {
        return false;
    }
    ADC_CTL1(WM_ADC_PERIPH) |= ADC_CTL1_CLB;
    return wait_for_calibration(ADC_CTL1_CLB);
}

static bool wait_for_calibration(uint32_t mask)
{
    uint32_t start = get_tick_ms();
    while ((ADC_CTL1(WM_ADC_PERIPH) & mask) != 0U)
    {
        if (get_tick_ms() - start >= ADC_TIMEOUT_MS)
        {
            return false;
        }
    }
    return true;
}
