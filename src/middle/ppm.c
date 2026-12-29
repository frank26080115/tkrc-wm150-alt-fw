/*
 * A hobby servo reads the width of a pulse repeated every 20 milliseconds. This file learns
 * the range of the knob while the meter is running and maps its position to a pulse width,
 * unless a USB command has taken control. TIMER0 channel 0 generates the pulses on PA8
 * independently of the display. The code here also checks the pin before enabling it and
 * handles conditions that require the output to stop.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "middle/ppm.h"

#include "wm_hardware.h"

#include "gd32f10x_rcu.h"

// -----------------------------------------------------------------------------
// Configuration and state
// -----------------------------------------------------------------------------

#define KNOB_LOW_SEED_Q4  (410U * 16U)  /* 10% of 4095, rounded half up. */
#define KNOB_HIGH_SEED_Q4 (3686U * 16U) /* 90% of 4095, rounded half up. */
#define PULSE_MIN_US      900U
#define PULSE_MAX_US      2100U
#define PWM_CONFIG        (TIMER_OC_MODE_PWM0 | TIMER_CHCTL0_CH0COMSEN)
/* The first low sample starts the clock. At 105 us per scan we need
 * another 191 intervals to cover one full 20 ms servo frame. That is
 * why the count includes one extra sample. Any high resets the count. */
#define SERVO_FRAME_US (WM_PULSE_OUTPUT_AUTO_RELOAD + 1U) /* 1 MHz counter */
#define RELEASE_SCANS  (1U + (SERVO_FRAME_US + WM_FULL_SCAN_US - 1U) / WM_FULL_SCAN_US)

/* Tell the bootloader this application can start with PA8 still held high. */
static const char pa8_check[] __attribute__((used, section(".pa8_check"))) = {'P', 'A', '8', '?'};

_Static_assert(KNOB_HIGH_SEED_Q4 > KNOB_LOW_SEED_Q4 && KNOB_HIGH_SEED_Q4 <= WM_ADC_Q4_MAX,
               "Invalid knob endpoint seeds");

static ppm_status_t output;
static bool         manual;
static bool         paused;
static unsigned     low_scans;

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static uint16_t map_position(uint16_t knob_q4);
static void     start_output(void);
static bool     timer_running(void);
static void     drive_low(void);

// -----------------------------------------------------------------------------
// Servo output
// -----------------------------------------------------------------------------

void setup_pulse_timer0(void)
{
    rcu_periph_clock_enable(RCU_GPIOA);
    /* PA8 doubles as the bootloader request input. Never force an externally
     * held pin low in order to test whether it has been released. */
    gpio_init(WM_PULSE_OUTPUT_PORT, GPIO_MODE_IPD, GPIO_OSPEED_50MHZ, WM_PULSE_OUTPUT_PIN);
    low_scans = 0;
    rcu_periph_clock_enable(RCU_TIMER0);
    timer_deinit(WM_PULSE_OUTPUT_TIMER);

    /* Reset leaves the upcounter and both output gates disabled. */
    TIMER_PSC(WM_PULSE_OUTPUT_TIMER)    = WM_PULSE_OUTPUT_PRESCALER;
    TIMER_CAR(WM_PULSE_OUTPUT_TIMER)    = WM_PULSE_OUTPUT_AUTO_RELOAD;
    TIMER_CHCTL0(WM_PULSE_OUTPUT_TIMER) = PWM_CONFIG;
    output                              = (ppm_status_t){.low_q4 = KNOB_LOW_SEED_Q4, .high_q4 = KNOB_HIGH_SEED_Q4};
    manual                              = false;
    paused                              = false;
}

void ppm_sample(uint16_t knob_q4)
{
    /* A fault blocks all pulses until reboot. Manual mode keeps sending the
     * commanded width. A calibration pause temporarily suppresses pulses. In all
     * three cases a knob reading must leave the timer alone. */
    if (output.fault || manual || paused)
    {
        return;
    }
    if (knob_q4 > WM_ADC_Q4_MAX)
    {
        ppm_fault();
        return;
    }

    if (!output.active)
    {
        /* A single low reading could be between two externally driven pulses.
         * Once the timer owns PA8, its own high pulses must not retrigger this. */
        if (gpio_input_bit_get(WM_PULSE_OUTPUT_PORT, WM_PULSE_OUTPUT_PIN) != RESET)
        {
            low_scans = 0;
            return;
        }
        if (++low_scans < RELEASE_SCANS)
        {
            return;
        }
    }

    output.width_us                    = map_position(knob_q4);
    TIMER_CH0CV(WM_PULSE_OUTPUT_TIMER) = output.width_us;
    if (!output.active)
    {
        /* The first pulse follows the current filtered knob, even at full travel. */
        start_output();
    }
}

void ppm_scan_gap(void)
{
    /* While waiting for PA8 release we need a continuous run of low samples. A gap
     * breaks that evidence. Once the timer is driving the pin, a planned gap such
     * as a settings save can leave the pulses running. */
    if (!output.active && !output.fault)
    {
        low_scans = 0;
    }
}

void ppm_pause(void)
{
    ppm_scan_gap();
    paused = true;
    if (output.active)
    {
        /* Both compare writes take effect on rollover. Keep PA8 assigned
         * to TIMER0 so a high pulse is never clipped or restarted. */
        TIMER_CH0CV(WM_PULSE_OUTPUT_TIMER) = 0;
    }
}

void ppm_resume(uint16_t knob_q4)
{
    /* Calibration wrote zero to the timer but kept output.active set
     * if we already owned PA8. Restore a manual setting unchanged.
     * In knob mode the operator may have turned the knob while pulses
     * were paused, so calculate a fresh width before the next frame. */
    paused = false;
    if (!output.active)
    {
        return; /* Faulted or still waiting for PA8 release. */
    }
    if (manual)
    {
        TIMER_CH0CV(WM_PULSE_OUTPUT_TIMER) = output.width_us;
    }
    else
    {
        /* A rollover or start_fast can precede the next DMA completion. */
        ppm_sample(knob_q4);
    }
}

bool ppm_override(int32_t width_us, uint16_t knob_q4)
{
    /* Even a manual pulse requires the normal pin release check to have passed. A
     * command cannot take ownership of PA8 while another device may be driving it. */
    if (!output.active || output.fault || paused)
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
    manual                             = true;
    output.width_us                    = (uint16_t)width_us;
    TIMER_CH0CV(WM_PULSE_OUTPUT_TIMER) = output.width_us;
    return true;
}

void ppm_fault(void)
{
    output.fault    = true;
    output.active   = false;
    output.width_us = 0;
    TIMER_CHCTL2(WM_PULSE_OUTPUT_TIMER) &= ~TIMER_CHCTL2_CH0EN;
    TIMER_CCHP(WM_PULSE_OUTPUT_TIMER) &= ~TIMER_CCHP_POEN;
    TIMER_CTL0(WM_PULSE_OUTPUT_TIMER) &= ~TIMER_CTL0_CEN;
    /* A fault before release must leave PA8 as a pulled-down input. */
    if (low_scans >= RELEASE_SCANS)
    {
        drive_low();
    }
}

ppm_status_t ppm_status(void)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    ppm_status_t status = output;
    /* During calibration the timer still owns PA8. Report zero to callers but keep
     * the saved width in output so a manual pulse can resume afterward. */
    if (paused)
    {
        status.active   = false;
        status.width_us = 0;
    }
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

    /* position / span is the percentage of the learned knob travel.
     * Keep the factor of 100 in position so we can compare against 3%
     * and 97% without rounding. At either end, a little knob noise should
     * leave the pulse at its limit. Low ADC gives the longest pulse. */
    uint32_t span     = output.high_q4 - output.low_q4;
    uint32_t position = 100U * (knob_q4 - output.low_q4);
    if (position <= 3U * span)
    {
        return PULSE_MAX_US;
    }
    if (position >= 97U * span)
    {
        return PULSE_MIN_US;
    }

    /* Map the middle 94% from 2100 us down to 900 us. Halfway gives
     * 900 + 47 * 1200 / 94 = 1500 us. Halve both 1200 and 94 before
     * multiplying so the largest possible numerator fits in uint32_t. */
    uint32_t numerator   = (97U * span - position) * ((PULSE_MAX_US - PULSE_MIN_US) / 2U);
    uint32_t denominator = 47U * span;
    return PULSE_MIN_US + (numerator + denominator / 2U) / denominator;
}

static void start_output(void)
{
    /* Transfer the initial compare and prescaler before routing PA8. Start
     * at the last low tick so the first rising edge occurs on rollover.
     * Subsequent writes stay shadowed until the next normal rollover. */
    TIMER_SWEVG(WM_PULSE_OUTPUT_TIMER) = TIMER_SWEVG_UPG;
    TIMER_CNT(WM_PULSE_OUTPUT_TIMER)   = WM_PULSE_OUTPUT_AUTO_RELOAD;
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
           (TIMER_CCHP(WM_PULSE_OUTPUT_TIMER) & TIMER_CCHP_POEN) && TIMER_CHCTL0(WM_PULSE_OUTPUT_TIMER) == PWM_CONFIG &&
           TIMER_PSC(WM_PULSE_OUTPUT_TIMER) == WM_PULSE_OUTPUT_PRESCALER &&
           TIMER_CAR(WM_PULSE_OUTPUT_TIMER) == WM_PULSE_OUTPUT_AUTO_RELOAD;
}

static void drive_low(void)
{
    gpio_bit_reset(WM_PULSE_OUTPUT_PORT, WM_PULSE_OUTPUT_PIN);
    gpio_init(WM_PULSE_OUTPUT_PORT, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, WM_PULSE_OUTPUT_PIN);
}
