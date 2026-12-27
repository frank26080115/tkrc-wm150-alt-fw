/* ADC0 continuous conversion and the interleaved DMA window used by WM150. */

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

static volatile uint16_t samples[WM_ADC_DMA_FRAME_COUNT][WM_ADC_SCAN_LENGTH];

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static void setup_adc_dma(void);
static bool wait_for_dma(uint32_t flag, uint32_t start);
static bool adc_run_calibration(void);
static bool wait_for_calibration(uint32_t mask);
static uint32_t sum_rank(unsigned rank);

// -----------------------------------------------------------------------------
// Scan setup and startup
// -----------------------------------------------------------------------------

void setup_adc0_scan(void)
{
    /* GD32's adc_regular_channel_config uses zero-based ranks. */
    static const uint8_t channels[WM_ADC_SCAN_LENGTH] = {
        [WM_AUX_SENSE_ADC_RANK - 1] = WM_AUX_SENSE_ADC_CHANNEL,
        [WM_VOLTAGE_SENSE_ADC_RANK - 1] = WM_VOLTAGE_SENSE_ADC_CHANNEL,
        [WM_CURRENT_SENSE_ADC_RANK - 1] = WM_CURRENT_SENSE_ADC_CHANNEL,
        [WM_UNKNOWN_SENSE_ADC_RANK - 1] = WM_UNKNOWN_SENSE_ADC_CHANNEL,
        [WM_PULSE_CONTROL_ADC_RANK - 1] = WM_PULSE_CONTROL_ADC_CHANNEL
    };

    rcu_periph_clock_enable(RCU_ADC0);
    gpio_init(GPIOA, GPIO_MODE_AIN, GPIO_OSPEED_50MHZ,
              WM_AUX_SENSE_PIN | WM_VOLTAGE_SENSE_PIN | WM_CURRENT_SENSE_PIN | WM_UNKNOWN_SENSE_PIN);
    gpio_init(WM_PULSE_CONTROL_PORT, GPIO_MODE_AIN, GPIO_OSPEED_50MHZ, WM_PULSE_CONTROL_PIN);
    adc_deinit(WM_ADC_PERIPH);
    adc_mode_config(ADC_MODE_FREE);
    adc_special_function_config(WM_ADC_PERIPH, ADC_SCAN_MODE, ENABLE);
    adc_special_function_config(WM_ADC_PERIPH, ADC_CONTINUOUS_MODE, ENABLE);
    adc_data_alignment_config(WM_ADC_PERIPH, ADC_DATAALIGN_RIGHT);
    adc_channel_length_config(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL, WM_ADC_SCAN_LENGTH);
    for (unsigned i = 0; i < WM_ADC_SCAN_LENGTH; ++i)
    {
        adc_regular_channel_config(WM_ADC_PERIPH, i, channels[i], WM_ADC_SAMPLE_TIME);
    }
    adc_external_trigger_source_config(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL,
                                       ADC0_1_2_EXTTRIG_REGULAR_NONE);
    adc_external_trigger_config(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL, ENABLE);
    setup_adc_dma();
}

bool adc_start_scan_dma(uint8_t *boot_seed)
{
    if (!adc_run_calibration())
    {
        return false;
    }

    dma_channel_enable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    adc_dma_mode_enable(WM_ADC_PERIPH);
    adc_software_trigger_enable(WM_ADC_PERIPH, ADC_REGULAR_CHANNEL);

    /* At half transfer the first scan is stable for another 3.36 ms.
     * Waiting until full transfer would race the circular DMA wrap. */
    uint32_t start = get_tick_ms();
    if (!wait_for_dma(DMA_FLAG_HTF, start))
    {
        return false;
    }
    uint8_t seed = 0;
    for (unsigned rank = 0; rank < WM_ADC_SCAN_LENGTH; ++rank)
    {
        seed |= (samples[0][rank] & 1U) << rank;
    }
    *boot_seed = seed;

    /* The metering functions still need all 64 scans populated. */
    return wait_for_dma(DMA_FLAG_FTF, start);
}

static bool wait_for_dma(uint32_t flag, uint32_t start)
{
    while (dma_flag_get(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, flag) == RESET)
    {
        if (!adc_scan_healthy() || get_tick_ms() - start >= ADC_TIMEOUT_MS)
        {
            return false;
        }
    }
    return adc_scan_healthy();
}

// -----------------------------------------------------------------------------
// Measurement inputs
// -----------------------------------------------------------------------------

uint32_t current_adc_sum(void)
{
    return sum_rank(WM_CURRENT_SENSE_ADC_RANK);
}

uint32_t voltage_adc_sum(void)
{
    return sum_rank(WM_VOLTAGE_SENSE_ADC_RANK);
}

uint32_t auxiliary_adc_sum(void)
{
    return sum_rank(WM_AUX_SENSE_ADC_RANK);
}

uint16_t average_pulse_control_adc(void)
{
    return (uint16_t)(sum_rank(WM_PULSE_CONTROL_ADC_RANK) / WM_ADC_DMA_FRAME_COUNT);
}

bool adc_scan_healthy(void)
{
    return dma_flag_get(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, DMA_FLAG_ERR) == RESET;
}

// -----------------------------------------------------------------------------
// Supporting functions
// -----------------------------------------------------------------------------

static void setup_adc_dma(void)
{
    dma_parameter_struct config = {
        .periph_addr = (uint32_t)(uintptr_t)&ADC_RDATA(WM_ADC_PERIPH),
        .periph_width = DMA_PERIPHERAL_WIDTH_16BIT,
        .periph_inc = DMA_PERIPH_INCREASE_DISABLE,
        .memory_addr = (uint32_t)(uintptr_t)samples,
        .memory_width = DMA_MEMORY_WIDTH_16BIT,
        .memory_inc = DMA_MEMORY_INCREASE_ENABLE,
        .number = WM_ADC_DMA_FRAME_COUNT * WM_ADC_SCAN_LENGTH,
        .direction = DMA_PERIPHERAL_TO_MEMORY,
        .priority = DMA_PRIORITY_ULTRA_HIGH
    };

    /* The stock half/full callbacks are empty. Read the rolling window
     * directly on SysTick and leave transfer interrupts disabled. */
    dma_deinit(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
    dma_init(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL, &config);
    dma_circulation_enable(WM_ADC_DMA_PERIPH, WM_ADC_DMA_CHANNEL);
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

static uint32_t sum_rank(unsigned rank)
{
    uint32_t sum = 0;
    for (unsigned i = 0; i < WM_ADC_DMA_FRAME_COUNT; ++i)
    {
        sum += samples[i][rank - 1U];
    }
    return sum;
}
