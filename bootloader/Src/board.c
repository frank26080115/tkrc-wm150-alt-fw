/*
 * The bootloader runs before the application has configured the board. This file starts the
 * clocks and reads the physical inputs used to decide whether to wait for a USB update. It
 * also controls the optional buzzer and prepares the hardware for the jump to the application,
 * which can inherit clocks that are already running.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "board.h"
#include "config.h"
#include "gd32f10x.h"
#if WM_BOOT_BEEPS
#include "gd32f10x_timer.h"
#endif

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------

#define PWM_PIN           GPIO_PIN_8
#define VOLTAGE_PIN       GPIO_PIN_4
#define VOLTAGE_CHANNEL   ADC_CHANNEL_4
#define KNOB_PIN          GPIO_PIN_0
#define KNOB_ADC_CHANNEL  ADC_CHANNEL_8
#define POLL_LIMIT        100000U

_Static_assert(HXTAL_VALUE * 9U == WM_BOOT_CORE_CLOCK_HZ, "WM150 requires an 8 MHz crystal");
_Static_assert(WM_BOOT_ADC_SAMPLES == 64U, "Voltage scale requires a 64-sample sum");
_Static_assert(WM_BOOT_KNOB_MAX_ADC <= 4095U, "Knob threshold exceeds the ADC range");

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static int adc_prepare(void);
static int adc_sample_sum(uint8_t channel, uint32_t *sum);
static int wait_for_bits(volatile uint32_t *reg, uint32_t mask, uint32_t expected);

// -----------------------------------------------------------------------------
// Startup and application handoff
// -----------------------------------------------------------------------------

int board_clock_init(void)
{
    /* The servo pin stays an input from reset through USB disconnect. The
     * pull-down has time to settle while the external clock starts. */
    rcu_periph_clock_enable(RCU_GPIOA);
    gpio_init(GPIOA, GPIO_MODE_IPD, GPIO_OSPEED_2MHZ, PWM_PIN);

    /* Reset starts on IRC8M. Leave it available for clock fault recovery. */
    rcu_osci_on(RCU_HXTAL);
    if (rcu_osci_stab_wait(RCU_HXTAL) != SUCCESS)
    {
        return 0;
    }

    rcu_predv0_config(RCU_PREDV0_DIV1);
    rcu_pll_config(RCU_PLLSRC_HXTAL, RCU_PLL_MUL9);
    rcu_osci_on(RCU_PLL_CK);
    if (rcu_osci_stab_wait(RCU_PLL_CK) != SUCCESS)
    {
        return 0;
    }

    fmc_wscnt_set(WS_WSCNT_2);
    rcu_ahb_clock_config(RCU_AHB_CKSYS_DIV1);
    rcu_apb1_clock_config(RCU_APB1_CKAHB_DIV2);
    rcu_apb2_clock_config(RCU_APB2_CKAHB_DIV1);
    rcu_adc_clock_config(RCU_CKADC_CKAPB2_DIV6);   /* 12 MHz */
    rcu_usb_clock_config(RCU_CKUSB_CKPLL_DIV1_5); /* 48 MHz */
    rcu_system_clock_source_config(RCU_CKSYSSRC_PLL);
    if (!wait_for_bits(&RCU_CFG0, RCU_CFG0_SCSS, RCU_SCSS_PLL))
    {
        return 0;
    }

    rcu_periph_clock_enable(RCU_GPIOB);
    return 1;
}

int board_entry_requested(void)
{
    /* An external signal must hold PA8 high. Leave TIMER0 and the servo
     * output driver off while checking the battery voltage and knob. */
    if (!board_pwm_pin_high())
    {
        return 0;
    }

    gpio_init(GPIOA, GPIO_MODE_AIN, GPIO_OSPEED_2MHZ, VOLTAGE_PIN);
    gpio_init(GPIOB, GPIO_MODE_AIN, GPIO_OSPEED_2MHZ, KNOB_PIN);
    rcu_periph_clock_enable(RCU_ADC0);
    adc_deinit(ADC0);
    uint32_t voltage_sum, knob_sum;
    /* For manual entry, a low input voltage is our best guess that USB alone is
     * powering the meter. Compare the knob sum to the limit multiplied by the
     * sample count, then check that PA8 stayed high through both measurements. */
    int requested = adc_prepare() &&
                    adc_sample_sum(VOLTAGE_CHANNEL, &voltage_sum) &&
                    board_usb_powered(voltage_sum) &&
                    adc_sample_sum(KNOB_ADC_CHANNEL, &knob_sum) &&
                    knob_sum <= WM_BOOT_KNOB_MAX_ADC * WM_BOOT_ADC_SAMPLES;
    adc_deinit(ADC0);
    rcu_periph_clock_disable(RCU_ADC0);
    gpio_init(GPIOA, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ, VOLTAGE_PIN);
    gpio_init(GPIOB, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ, KNOB_PIN);
    return requested && board_pwm_pin_high();
}

void board_prepare_application(void)
{
    /* Keep HXTAL, PLL x9, the bus dividers and flash wait states intact.
     * Application SystemInit checks RCU_CTL, RCU_CFG0 and FMC_WS before
     * reusing this 72 MHz clock. Keep both sides in sync if it changes. */
    /* Keep the weak PA8 pull-down across handoff until the application
     * has checked the input and can enable the servo driver. */
    rcu_periph_clock_disable(RCU_GPIOA);
    rcu_periph_clock_disable(RCU_GPIOB);
}

// -----------------------------------------------------------------------------
// Battery voltage and knob sampling
// -----------------------------------------------------------------------------

static int adc_prepare(void)
{
    /* ADC0 has just been reset. Use one right-aligned conversion per trigger. */
    adc_external_trigger_source_config(ADC0, ADC_REGULAR_CHANNEL, ADC0_1_2_EXTTRIG_REGULAR_NONE);
    adc_external_trigger_config(ADC0, ADC_REGULAR_CHANNEL, ENABLE);
    adc_enable(ADC0);
    for (unsigned i = 0; i < WM_BOOT_CORE_CLOCK_HZ / 1000U; ++i)
    {
        __NOP();
    }

    /* Bound both calibration waits so a faulty ADC cannot block normal boot. */
    ADC_CTL1(ADC0) |= ADC_CTL1_RSTCLB;
    if (!wait_for_bits(&ADC_CTL1(ADC0), ADC_CTL1_RSTCLB, 0U))
    {
        return 0;
    }
    ADC_CTL1(ADC0) |= ADC_CTL1_CLB;
    return wait_for_bits(&ADC_CTL1(ADC0), ADC_CTL1_CLB, 0U);
}

static int adc_sample_sum(uint8_t channel, uint32_t *sum)
{
    adc_regular_channel_config(ADC0, 0U, channel, ADC_SAMPLETIME_239POINT5);
    *sum = 0;
    /* Discard the first conversion after selecting each analog input. */
    for (unsigned i = 0; i <= WM_BOOT_ADC_SAMPLES; ++i)
    {
        adc_flag_clear(ADC0, ADC_FLAG_EOC);
        adc_software_trigger_enable(ADC0, ADC_REGULAR_CHANNEL);
        if (!wait_for_bits(&ADC_STAT(ADC0), ADC_FLAG_EOC, ADC_FLAG_EOC))
        {
            return 0;
        }
        uint32_t sample = adc_regular_data_read(ADC0);
        if (i != 0U)
        {
            *sum += sample;
        }
    }
    return 1;
}

// -----------------------------------------------------------------------------
// Nonblocking PB11 tone output
// -----------------------------------------------------------------------------

#if WM_BOOT_BEEPS
#define BEEP_PERIOD (WM_BOOT_CORE_CLOCK_HZ / 2000U)

void board_beep_init(void)
{
    /* APB1 is divided by two, so both timer clocks are 72 MHz.
     * TIMER1_CH3 on PB11 uses partial remap 10. Only CH3 drives a pin. */
    rcu_periph_clock_enable(RCU_AF);
    rcu_periph_clock_enable(RCU_TIMER1);
    rcu_periph_clock_enable(RCU_TIMER2);
    gpio_pin_remap_config(GPIO_TIMER1_PARTIAL_REMAP1, ENABLE);
    TIMER_CAR(TIMER1) = BEEP_PERIOD - 1U;
    TIMER_CHCTL1(TIMER1) = TIMER_OC_MODE_PWM0 << 8;
    TIMER_CH3CV(TIMER1) = 0;
    TIMER_CHCTL2(TIMER1) = TIMER_CHCTL2_CH3EN;
    TIMER_SWEVG(TIMER1) = TIMER_SWEVG_UPG;
    TIMER_CTL0(TIMER1) = TIMER_CTL0_CEN;
    gpio_init(GPIOB, GPIO_MODE_AF_PP, GPIO_OSPEED_2MHZ, GPIO_PIN_11);

    /* SysTick wakes the foreground but may miss ticks during page erases.
     * TIMER2 and the PWM waveform continue running in hardware. */
    TIMER_PSC(TIMER2) = WM_BOOT_CORE_CLOCK_HZ / (1000U * BOOT_TICKS_PER_MS) - 1U;
    TIMER_CAR(TIMER2) = UINT16_MAX;
    TIMER_SWEVG(TIMER2) = TIMER_SWEVG_UPG;
    TIMER_CTL0(TIMER2) = TIMER_CTL0_CEN;
}

void board_beep_output(int on)
{
    TIMER_CH3CV(TIMER1) = on ? BEEP_PERIOD / 2U : 0U;
}

uint16_t board_beep_ticks(void)
{
    return TIMER_CNT(TIMER2);
}

void board_beep_shutdown(void)
{
    /* Leave PB11 low and return both timers to reset state before handoff. */
    gpio_bit_reset(GPIOB, GPIO_PIN_11);
    gpio_init(GPIOB, GPIO_MODE_OUT_PP, GPIO_OSPEED_2MHZ, GPIO_PIN_11);
    gpio_pin_remap_config(GPIO_TIMER1_PARTIAL_REMAP1, DISABLE);
    rcu_periph_reset_enable(RCU_TIMER1RST);
    rcu_periph_reset_enable(RCU_TIMER2RST);
    rcu_periph_reset_disable(RCU_TIMER1RST);
    rcu_periph_reset_disable(RCU_TIMER2RST);
    rcu_periph_clock_disable(RCU_TIMER1);
    rcu_periph_clock_disable(RCU_TIMER2);
    rcu_periph_clock_disable(RCU_AF);
}
#endif

// -----------------------------------------------------------------------------
// Small helpers
// -----------------------------------------------------------------------------

int board_pwm_pin_high(void)
{
    return gpio_input_bit_get(GPIOA, PWM_PIN) == SET;
}

static int wait_for_bits(volatile uint32_t *reg, uint32_t mask, uint32_t expected)
{
    for (unsigned i = 0; i < POLL_LIMIT; ++i)
    {
        if ((*reg & mask) == expected)
        {
            return 1;
        }
    }
    return 0;
}
