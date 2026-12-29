/*
 * The analog-to-digital converter (ADC) turns voltages on the board into numbers. In normal
 * operation ADC0 reads five inputs in sequence. In PC stream mode TIMER2 sets the pace for
 * voltage and current readings, normally triggering two converters together. The direct memory
 * access controller (DMA) fills one half of a buffer while the interrupt handler passes the
 * completed half to the meter.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "middle/adc.h"

#include "sys_utils.h"
#include "wm_hardware.h"

// -----------------------------------------------------------------------------
// Configuration and storage
// -----------------------------------------------------------------------------

#define ADC_TIMEOUT_MS 11U
#define DMA_INTERRUPTS (DMA_INT_HTF | DMA_INT_FTF | DMA_INT_ERR)
#define DMA_EVENTS     (DMA_FLAG_HTF | DMA_FLAG_FTF | DMA_FLAG_ERR)

typedef enum
{
    SCAN_OFF,
    SCAN_METER,
    SCAN_FAST
} scan_mode_t;

/* The interrupt takes a single snapshot of the channel zero status bits. */
_Static_assert(WM_ADC_DMA_CHANNEL == DMA_CH0, "DMA interrupt flag position");

static const uint8_t full_channels[WM_ADC_SCAN_LENGTH] = {[WM_RANK_AUX]     = WM_AUX_SENSE_ADC_CHANNEL,
                                                          [WM_RANK_VOLTAGE] = WM_VOLTAGE_SENSE_ADC_CHANNEL,
                                                          [WM_RANK_CURRENT] = WM_CURRENT_SENSE_ADC_CHANNEL,
                                                          [WM_RANK_UNKNOWN] = WM_UNKNOWN_SENSE_ADC_CHANNEL,
                                                          [WM_RANK_KNOB]    = WM_PULSE_CONTROL_ADC_CHANNEL};
static const uint8_t fast_channels[]                   = {WM_VOLTAGE_SENSE_ADC_CHANNEL, WM_CURRENT_SENSE_ADC_CHANNEL};

_Static_assert(WM_FAST_DMA_WORDS >= WM_ADC_SCAN_LENGTH, "DMA half must fit both tables");
/* In parallel mode the 32-bit DMA write to little-endian SRAM places
 * ADC0 (low half, voltage) before ADC1 (high half, current). This gives
 * both acquisition methods the same interleaved uint16_t layout. */
_Alignas(uint32_t) static volatile uint16_t samples[2U * WM_FAST_DMA_WORDS];
static volatile scan_mode_t active_mode;
/* active_mode is what is running now. configured_hz remembers which
 * setup the ADC can reuse after a stop. Zero means five-channel meter
 * scans, so the initial "no setup yet" value has to be something else. */
static uint32_t          configured_hz = UINT32_MAX;
static volatile uint32_t expected_event;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static bool     deliver_scan(bool fast, uint32_t event);
static void     setup_channels(uint32_t fast_hz, bool dual);
static void     setup_fast_timer(uint32_t fast_hz);
static void     setup_adc_dma(bool fast, bool dual);
static unsigned half_transfers(bool fast);
static bool     adc_run_calibration(uint32_t adc);
static bool     wait_for_calibration(uint32_t adc, uint32_t mask);

// -----------------------------------------------------------------------------
// Scan setup and shutdown
// -----------------------------------------------------------------------------

bool adc_start(uint32_t fast_hz)
{
    bool        fast = fast_hz != 0;
    scan_mode_t mode = fast ? SCAN_FAST : SCAN_METER;
    bool        dual = fast && WM_FAST_DUAL_ADC;

    rcu_periph_clock_enable(RCU_ADC0);
    adc_stop();
    if (fast)
    {
        setup_fast_timer(fast_hz);
    }
    if (dual)
    {
        rcu_periph_clock_enable(RCU_ADC1);
    }
    active_mode = mode;
    /* ADC disable stops conversion but retains the sequence and calibration.
     * Re-arm DMA from rank one after a save without resetting ADC0. */
    if (configured_hz != fast_hz)
    {
        /* Mark the setup incomplete until calibration succeeds. Otherwise a failed
         * attempt followed by a retry at the same rate could skip calibration. */
        configured_hz = UINT32_MAX;
        setup_channels(fast_hz, dual);
    }
    adc_enable(WM_ADC_PERIPH);
    if (dual)
    {
        adc_enable(ADC1);
    }
    delay_ms(1);
    if (configured_hz != fast_hz)
    {
        /* This is the converter hardware calibrating itself after a setup change.
         * The user calibration points that turn counts into volts and amps are
         * separate and stay in memory. */
        if (!adc_run_calibration(WM_ADC_PERIPH) || (dual && !adc_run_calibration(ADC1)))
        {
            adc_stop();
            return false;
        }
        configured_hz = fast_hz;
    }

    setup_adc_dma(fast, dual);
    expected_event = DMA_FLAG_HTF;
    NVIC_SetPriority(WM_ADC_DMA_IRQ, 1U);
    NVIC_ClearPendingIRQ(WM_ADC_DMA_IRQ);
    NVIC_EnableIRQ(WM_ADC_DMA_IRQ);
    dma_channel_enable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    adc_dma_mode_enable(WM_ADC_PERIPH);
    if (fast)
    {
        /* One PA4/PA6 pair per rising TRGO edge. Start only after DMA. */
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
    if (active_mode == SCAN_FAST)
    {
        TIMER_CTL0(WM_FAST_TIMER) = 0;
        if (WM_FAST_DUAL_ADC)
        {
            adc_disable(ADC1);
        }
    }
    active_mode = SCAN_OFF;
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
    scan_mode_t mode  = active_mode;
    uint32_t    event = DMA_INTF(WM_ADC_DMA_PERIPH) & DMA_EVENTS;
    if (mode != SCAN_OFF && event && !deliver_scan(mode == SCAN_FAST, event))
    {
        runtime_adc_fault_isr();
    }
    __set_PRIMASK(mask);
}

static bool deliver_scan(bool fast, uint32_t event)
{
    /* Any error, both completions together or an unexpected half means
     * we cannot establish which scan is next. Check the live write position
     * as well. At full transfer the count may read zero before reloading. */
    unsigned transfers = half_transfers(fast);
    uint32_t remaining = DMA_CHCNT(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    /* HTF means the first half is ready. DMA should now be writing the second
     * half, so at most half the transfers remain. FTF means the second half is
     * ready and the counter is about to reload or has already wrapped. */
    bool first = event == DMA_FLAG_HTF;
    if (event != expected_event || remaining > 2U * transfers || first != (remaining > 0U && remaining <= transfers))
    {
        return false;
    }
    dma_interrupt_flag_clear(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, event);

    uint16_t scan[WM_FAST_DMA_WORDS];
    unsigned count  = fast ? WM_FAST_DMA_WORDS : WM_ADC_SCAN_LENGTH;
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
    return active_mode == SCAN_OFF || !(DMA_INTF(WM_ADC_DMA_PERIPH) & DMA_EVENTS);
}

// -----------------------------------------------------------------------------
// Supporting functions
// -----------------------------------------------------------------------------

static void setup_channels(uint32_t fast_hz, bool dual)
{
    bool           fast        = fast_hz != 0;
    uint8_t        sample_time = fast ? WM_FAST_SAMPLE_TIME(fast_hz) : WM_ADC_SAMPLE_TIME;
    const uint8_t* channels    = fast ? fast_channels : full_channels;
    /* A rank is one position in a single converter's scan order. With two
     * converters, ADC0 only needs one position because ADC1 reads current at the
     * same time. With just ADC0, voltage and current take two positions. */
    unsigned ranks = fast ? (dual ? 1U : 2U) : WM_ADC_SCAN_LENGTH;

    gpio_init(GPIOA,
              GPIO_MODE_AIN,
              GPIO_OSPEED_50MHZ,
              WM_AUX_SENSE_PIN | WM_VOLTAGE_SENSE_PIN | WM_CURRENT_SENSE_PIN | WM_UNKNOWN_SENSE_PIN);
    gpio_init(WM_PULSE_CONTROL_PORT, GPIO_MODE_AIN, GPIO_OSPEED_50MHZ, WM_PULSE_CONTROL_PIN);
    adc_deinit(WM_ADC_PERIPH);
    if (dual)
    {
        /* ADC1 reset defaults give one right-aligned, non-continuous rank.
         * GD32F10x manual 11.5 requires both trigger gates enabled. Leave
         * ADC1 on the software selector so TIMER2 triggers via ADC0 only. */
        adc_deinit(ADC1);
        adc_regular_channel_config(ADC1, 0, WM_CURRENT_SENSE_ADC_CHANNEL, sample_time);
        adc_external_trigger_source_config(ADC1, ADC_REGULAR_CHANNEL, ADC0_1_2_EXTTRIG_REGULAR_NONE);
        adc_external_trigger_config(ADC1, ADC_REGULAR_CHANNEL, ENABLE);
    }
    adc_mode_config(dual ? ADC_DAUL_REGULAL_PARALLEL : ADC_MODE_FREE);
    adc_special_function_config(WM_ADC_PERIPH, ADC_SCAN_MODE, dual ? DISABLE : ENABLE);
    adc_special_function_config(WM_ADC_PERIPH, ADC_CONTINUOUS_MODE, fast ? DISABLE : ENABLE);
    adc_data_alignment_config(WM_ADC_PERIPH, ADC_DATAALIGN_RIGHT);
    adc_channel_length_config(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL, ranks);
    for (unsigned i = 0; i < ranks; ++i)
    {
        adc_regular_channel_config(WM_ADC_PERIPH, i, channels[i], sample_time);
    }
    adc_external_trigger_source_config(WM_ADC_PERIPH,
                                       ADC_REGULAR_CHANNEL,
                                       fast ? ADC0_1_EXTTRIG_REGULAR_T2_TRGO : ADC0_1_2_EXTTRIG_REGULAR_NONE);
    adc_external_trigger_config(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL, ENABLE);
}

static void setup_fast_timer(uint32_t fast_hz)
{
    rcu_periph_clock_enable(RCU_TIMER2);
    timer_deinit(WM_FAST_TIMER);
    TIMER_PSC(WM_FAST_TIMER) = 0;
    uint32_t ticks           = WM_FAST_TIMER_HZ / fast_hz;
    TIMER_CAR(WM_FAST_TIMER) = ticks - 1U;
    /* On the WM150 the short update TRGO left ADC0 idle. Use the internal
     * CH0 reference instead. PWM1 starts low and rises halfway through
     * each period. Keep the output gate closed because PA6 is an ADC pin. */
    TIMER_CH0CV(WM_FAST_TIMER)  = ticks / 2U;
    TIMER_CHCTL0(WM_FAST_TIMER) = TIMER_OC_MODE_PWM1;
    TIMER_SWEVG(WM_FAST_TIMER)  = TIMER_SWEVG_UPG;
    TIMER_INTF(WM_FAST_TIMER)   = 0;
    TIMER_CTL1(WM_FAST_TIMER)   = TIMER_TRI_OUT_SRC_O0CPRE;
}

static void setup_adc_dma(bool fast, bool dual)
{
    dma_parameter_struct config = {.periph_addr  = (uintptr_t)&ADC_RDATA(WM_ADC_PERIPH),
                                   .periph_width = dual ? DMA_PERIPHERAL_WIDTH_32BIT : DMA_PERIPHERAL_WIDTH_16BIT,
                                   .periph_inc   = DMA_PERIPH_INCREASE_DISABLE,
                                   .memory_addr  = (uintptr_t)samples,
                                   .memory_width = dual ? DMA_MEMORY_WIDTH_32BIT : DMA_MEMORY_WIDTH_16BIT,
                                   .memory_inc   = DMA_MEMORY_INCREASE_ENABLE,
                                   .number       = 2U * half_transfers(fast),
                                   .direction    = DMA_PERIPHERAL_TO_MEMORY,
                                   .priority     = DMA_PRIORITY_ULTRA_HIGH};
    dma_deinit(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    dma_init(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, &config);
    dma_circulation_enable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    dma_interrupt_enable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, DMA_INTERRUPTS);
}

static unsigned half_transfers(bool fast)
{
    /* The DMA counter counts moves, while the runtime counts 16-bit
     * readings. A normal half holds five moves. A fast half always holds
     * 15 pairs, requiring 15 packed 32-bit moves with two converters or
     * 30 individual 16-bit moves with one. */
    return fast ? (WM_FAST_DUAL_ADC ? WM_FAST_BATCH_PAIRS : WM_FAST_DMA_WORDS) : WM_ADC_SCAN_LENGTH;
}

static bool adc_run_calibration(uint32_t adc)
{
    /* Keep the stock timeouts. The SDK's combined helper waits forever. */
    ADC_CTL1(adc) |= ADC_CTL1_RSTCLB;
    if (!wait_for_calibration(adc, ADC_CTL1_RSTCLB))
    {
        return false;
    }
    ADC_CTL1(adc) |= ADC_CTL1_CLB;
    return wait_for_calibration(adc, ADC_CTL1_CLB);
}

static bool wait_for_calibration(uint32_t adc, uint32_t mask)
{
    uint32_t start = get_tick_ms();
    while ((ADC_CTL1(adc) & mask) != 0U)
    {
        if (get_tick_ms() - start >= ADC_TIMEOUT_MS)
        {
            return false;
        }
    }
    return true;
}
