/* System reset, SysTick timekeeping and TIMER2 notifications on PB11. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "sys_utils.h"

#include "cli.h"
#include "main.h"
#include "wm_hardware.h"

// -----------------------------------------------------------------------------
// Configuration and types
// -----------------------------------------------------------------------------

#define COMPARE_PERIOD       (WM_COMPARE_TIMER_AUTO_RELOAD + 1U)
#define ALERT_TONE           8U
#define ALERT_REPEAT_STEPS   18U

typedef struct
{
    uint16_t high_ticks;
    uint16_t low_ticks;
} tone_t;

// -----------------------------------------------------------------------------
// Globals
// -----------------------------------------------------------------------------

/* Two arrays at 0x200001BC in the stock initialized data, paired by tone.
 * Each tick is 2/3 us. Selections start at 1 and 0 means silent.
 */
static const tone_t tones[] = {
    {318U, 638U}, {354U, 497U}, {379U, 379U}, {417U, 298U},
    {425U, 212U}, {426U, 142U}, {424U,  84U}, {632U, 126U}
};

static volatile uint32_t tick_ms;
static uint32_t ui_random_state;
static volatile uint16_t tone_selection;
static volatile uint8_t sequence_step;
static volatile bool voltage_alert;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static void start_tone_sequence(uint16_t selection, uint16_t delay_ticks);
static void advance_tone_sequence(void);
static void toggle_tone_output(void);
static void start_tone_output(void);
static void stop_tone_output(void);
static void arm_compare(uint16_t channel, uint32_t interrupt, uint16_t delay_ticks);

// -----------------------------------------------------------------------------
// Interrupt dispatch
// -----------------------------------------------------------------------------

void SysTick_Handler(void)
{
    /* The stock SysTick handler at 0x0800C82C branches to 0x0800EEE0. */
    ++tick_ms;
    wm_periodic_tick();
}

void TIMER2_IRQHandler(void)
{
    if (timer_interrupt_flag_get(WM_COMPARE_TIMER, TIMER_INT_FLAG_CH1) == SET)
    {
        timer_interrupt_flag_clear(WM_COMPARE_TIMER, TIMER_INT_FLAG_CH1);
        toggle_tone_output();
    }
    if (timer_interrupt_flag_get(WM_COMPARE_TIMER, TIMER_INT_FLAG_CH2) == SET)
    {
        timer_interrupt_flag_clear(WM_COMPARE_TIMER, TIMER_INT_FLAG_CH2);
        advance_tone_sequence();
    }
}

// -----------------------------------------------------------------------------
// System services
// -----------------------------------------------------------------------------

void system_reset(void)
{
    NVIC_SystemReset();
}

uint32_t get_tick_ms(void)
{
    return tick_ms;
}

void delay_ms(uint32_t milliseconds)
{
    uint32_t start = get_tick_ms();
    /* Include the initial partial tick, as in the stock delay at 0x0800A508. */
    if (milliseconds != UINT32_MAX)
    {
        ++milliseconds;
    }
    while (get_tick_ms() - start < milliseconds)
    {
        /* Calibration can wait indefinitely for the operator. */
        cli_process();
        __WFI();
    }
}

// -----------------------------------------------------------------------------
// UI choices
// -----------------------------------------------------------------------------

void seed_ui_random(uint8_t seed)
{
    /* xorshift32 needs nonzero state, including when all ADC low bits are 0. */
    ui_random_state = (uint32_t)seed + 1U;
}

uint32_t ui_random(void)
{
    /* Foreground only. Avoid the newlib-nano srand() heap allocation. */
    uint32_t x = ui_random_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    ui_random_state = x;
    return x;
}

// -----------------------------------------------------------------------------
// Notifications and alarms
// -----------------------------------------------------------------------------

void start_notification_tones(uint16_t selection)
{
    if (!voltage_alert && selection > 0U && selection <= ALERT_TONE)
    {
        start_tone_sequence(selection, 15000U);
    }
}

void set_voltage_alert(bool active)
{
    if (active == voltage_alert)
    {
        return;
    }
    voltage_alert = active;
    if (active)
    {
        start_tone_sequence(ALERT_TONE, 1000U);
    }
    else
    {
        stop_alert_tone();
    }
}

/* The calibration sequence uses a sustained tone between steps. */
void schedule_alert_tone(uint16_t selection)
{
    if (!voltage_alert && selection > 0U && selection <= ALERT_TONE)
    {
        stop_alert_tone();
        tone_selection = selection;
        start_tone_output();
    }
}

void stop_alert_tone(void)
{
    timer_interrupt_disable(WM_COMPARE_TIMER, TIMER_INT_CH2);
    stop_tone_output();
    sequence_step = 0U;
}

// -----------------------------------------------------------------------------
// TIMER2 compare events
// -----------------------------------------------------------------------------

static void start_tone_sequence(uint16_t selection, uint16_t delay_ticks)
{
    stop_alert_tone();
    tone_selection = selection;
    sequence_step = 1U;
    arm_compare(WM_ALERT_SEQUENCE_CHANNEL, TIMER_INT_CH2, delay_ticks);
}

/* CH2 stays at the same counter value and fires once per 40 ms period.
 * A notification lasts one period. The alarm repeats every 18 periods.
 */
static void advance_tone_sequence(void)
{
    if (sequence_step == 1U)
    {
        start_tone_output();
    }
    else if (sequence_step == 2U)
    {
        if (!voltage_alert)
        {
            stop_alert_tone();
            return;
        }
        stop_tone_output();
    }
    sequence_step = (sequence_step == ALERT_REPEAT_STEPS) ? 1U : sequence_step + 1U;
}

static void toggle_tone_output(void)
{
    static bool high;
    const tone_t *tone = &tones[tone_selection - 1U];
    uint16_t duration = high ? tone->high_ticks : tone->low_ticks;
    gpio_bit_write(WM_ALERT_OUTPUT_PORT, WM_ALERT_OUTPUT_PIN, high ? SET : RESET);
    high = !high;

    /* Schedule from the previous match so IRQ latency cannot shift the pitch. */
    TIMER_CH1CV(WM_COMPARE_TIMER) = (TIMER_CH1CV(WM_COMPARE_TIMER) + duration) % COMPARE_PERIOD;
}

static void start_tone_output(void)
{
    arm_compare(WM_ALERT_TOGGLE_CHANNEL, TIMER_INT_CH1, 100U);
}

static void stop_tone_output(void)
{
    timer_interrupt_disable(WM_COMPARE_TIMER, TIMER_INT_CH1);
    gpio_bit_reset(WM_ALERT_OUTPUT_PORT, WM_ALERT_OUTPUT_PIN);
}

static void arm_compare(uint16_t channel, uint32_t interrupt, uint16_t delay_ticks)
{
    uint16_t match = (uint16_t)((TIMER_CNT(WM_COMPARE_TIMER) + delay_ticks) % COMPARE_PERIOD);
    timer_channel_output_pulse_value_config(WM_COMPARE_TIMER, channel, match);
    timer_interrupt_flag_clear(WM_COMPARE_TIMER, interrupt);
    timer_interrupt_enable(WM_COMPARE_TIMER, interrupt);
}
