/* WM150 servo output. Learn knob travel in RAM and generate the 50 Hz
 * TIMER0 CH0 waveform independently of ADC and display updates. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "middle/ppm.h"

#include "wm_hardware.h"

#include "gd32f10x_rcu.h"

// -----------------------------------------------------------------------------
// Configuration and state
// -----------------------------------------------------------------------------

#define KNOB_LOW_SEED_Q4    (410U * 16U)   /* 10% of 4095, rounded half up. */
#define KNOB_HIGH_SEED_Q4   (3686U * 16U)  /* 90% of 4095, rounded half up. */
#define PULSE_MIN_US        900U
#define PULSE_MAX_US        2100U
#define PWM_CONFIG          (TIMER_OC_MODE_PWM0 | TIMER_CHCTL0_CH0COMSEN)

_Static_assert(KNOB_HIGH_SEED_Q4 > KNOB_LOW_SEED_Q4 && KNOB_HIGH_SEED_Q4 <= WM_ADC_Q4_MAX,
               "Invalid knob endpoint seeds");

static ppm_status_t output;
static bool manual;

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static uint16_t map_position(uint16_t knob_q4);
static void start_output(void);
static bool timer_running(void);
static void drive_low(void);

// -----------------------------------------------------------------------------
// Servo output
// -----------------------------------------------------------------------------

void setup_pulse_timer0(void)
{
    rcu_periph_clock_enable(RCU_GPIOA);
    drive_low();
    rcu_periph_clock_enable(RCU_TIMER0);
    timer_deinit(WM_PULSE_OUTPUT_TIMER);

    /* Reset leaves the upcounter and both output gates disabled. */
    TIMER_PSC(WM_PULSE_OUTPUT_TIMER) = WM_PULSE_OUTPUT_PRESCALER;
    TIMER_CAR(WM_PULSE_OUTPUT_TIMER) = WM_PULSE_OUTPUT_AUTO_RELOAD;
    TIMER_CHCTL0(WM_PULSE_OUTPUT_TIMER) = PWM_CONFIG;
    output = (ppm_status_t){.low_q4 = KNOB_LOW_SEED_Q4, .high_q4 = KNOB_HIGH_SEED_Q4};
    manual = false;
}

void ppm_sample(uint16_t knob_q4)
{
    if (output.fault || manual)
    {
        return;
    }
    if (knob_q4 > WM_ADC_Q4_MAX)
    {
        ppm_fault();
        return;
    }

    output.width_us = map_position(knob_q4);
    TIMER_CH0CV(WM_PULSE_OUTPUT_TIMER) = output.width_us;
    if (!output.active)
    {
        /* Intentional direct servo output. The first pulse follows the knob,
         * even at full travel. There is no arming step or startup warning. */
        start_output();
    }
}

bool ppm_override(int32_t width_us, uint16_t knob_q4)
{
    if (!output.active || output.fault)
    {
        return false;
    }
    if (width_us < 0)
    {
        /* Apply the live position before a following start_fast can freeze it. */
        manual = false;
        ppm_sample(knob_q4);
        return !output.fault;
    }
    if ((uint32_t)width_us < PULSE_MIN_US || (uint32_t)width_us > PULSE_MAX_US)
    {
        return false;
    }
    manual = true;
    output.width_us = (uint16_t)width_us;
    TIMER_CH0CV(WM_PULSE_OUTPUT_TIMER) = output.width_us;
    return true;
}

void ppm_fault(void)
{
    output.fault = true;
    output.active = false;
    output.width_us = 0;
    TIMER_CHCTL2(WM_PULSE_OUTPUT_TIMER) &= ~TIMER_CHCTL2_CH0EN;
    TIMER_CCHP(WM_PULSE_OUTPUT_TIMER) &= ~TIMER_CCHP_POEN;
    TIMER_CTL0(WM_PULSE_OUTPUT_TIMER) &= ~TIMER_CTL0_CEN;
    drive_low();
}

ppm_status_t ppm_status(void)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    ppm_status_t status = output;
    __set_PRIMASK(mask);
    return status;
}

// -----------------------------------------------------------------------------
// Travel mapping and timer control
// -----------------------------------------------------------------------------

static uint16_t map_position(uint16_t knob_q4)
{
    if (knob_q4 < output.low_q4)
    {
        output.low_q4 = knob_q4;
    }
    if (knob_q4 > output.high_q4)
    {
        output.high_q4 = knob_q4;
    }

    /* Low ADC gives the longest pulse. Keep the full Q4 precision through
     * both 3% deadbands, rounding only the final width to microseconds. */
    uint32_t span = output.high_q4 - output.low_q4;
    uint32_t position = 100U * (knob_q4 - output.low_q4);
    if (position <= 3U * span)
    {
        return PULSE_MAX_US;
    }
    if (position >= 97U * span)
    {
        return PULSE_MIN_US;
    }

    /* Reduce 1200 / 94 to 600 / 47 so even full travel fits uint32_t. */
    uint32_t numerator = (97U * span - position) * ((PULSE_MAX_US - PULSE_MIN_US) / 2U);
    uint32_t denominator = 47U * span;
    return PULSE_MIN_US + (numerator + denominator / 2U) / denominator;
}

static void start_output(void)
{
    /* Transfer the initial compare and prescaler before routing PA8. Start
     * at the last low tick so the first rising edge occurs on rollover.
     * Subsequent writes stay shadowed until the next normal rollover. */
    TIMER_SWEVG(WM_PULSE_OUTPUT_TIMER) = TIMER_SWEVG_UPG;
    TIMER_CNT(WM_PULSE_OUTPUT_TIMER) = WM_PULSE_OUTPUT_AUTO_RELOAD;
    if (TIMER_CH0CV(WM_PULSE_OUTPUT_TIMER) != output.width_us ||
        TIMER_CNT(WM_PULSE_OUTPUT_TIMER) != WM_PULSE_OUTPUT_AUTO_RELOAD)
    {
        ppm_fault();
        return;
    }
    TIMER_CHCTL2(WM_PULSE_OUTPUT_TIMER) |= TIMER_CHCTL2_CH0EN;
    TIMER_CCHP(WM_PULSE_OUTPUT_TIMER) |= TIMER_CCHP_POEN;
    gpio_init(WM_PULSE_OUTPUT_PORT, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, WM_PULSE_OUTPUT_PIN);
    TIMER_CTL0(WM_PULSE_OUTPUT_TIMER) |= TIMER_CTL0_CEN;
    if (!timer_running())
    {
        ppm_fault();
        return;
    }
    output.active = true;
}

static bool timer_running(void)
{
    return (TIMER_CTL0(WM_PULSE_OUTPUT_TIMER) & TIMER_CTL0_CEN) &&
           (TIMER_CHCTL2(WM_PULSE_OUTPUT_TIMER) & TIMER_CHCTL2_CH0EN) &&
           (TIMER_CCHP(WM_PULSE_OUTPUT_TIMER) & TIMER_CCHP_POEN) &&
           TIMER_CHCTL0(WM_PULSE_OUTPUT_TIMER) == PWM_CONFIG &&
           TIMER_PSC(WM_PULSE_OUTPUT_TIMER) == WM_PULSE_OUTPUT_PRESCALER &&
           TIMER_CAR(WM_PULSE_OUTPUT_TIMER) == WM_PULSE_OUTPUT_AUTO_RELOAD;
}

static void drive_low(void)
{
    gpio_bit_reset(WM_PULSE_OUTPUT_PORT, WM_PULSE_OUTPUT_PIN);
    gpio_init(WM_PULSE_OUTPUT_PORT, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, WM_PULSE_OUTPUT_PIN);
}
