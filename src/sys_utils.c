/*
 * Several parts of the meter need to know how much time has passed, including while the
 * processor is busy saving settings. This file uses TIMER1 to track elapsed time and a regular
 * SysTick interrupt to service work that needs attention every millisecond. It also provides
 * the reset sequence, random choices for the display and timing for optional beeps.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "sys_utils.h"

#include "boot_request.h"
#include "runtime.h"
#include "wm_hardware.h"

#include <stdbool.h>

// -----------------------------------------------------------------------------
// Configuration and types
// -----------------------------------------------------------------------------

#define COMPARE_PERIOD (WM_COMPARE_TIMER_AUTO_RELOAD + 1U)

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
    {318U, 638U}, {354U, 497U}, {379U, 379U}, {417U, 298U}, {425U, 212U}, {426U, 142U}, {424U, 84U}, {632U, 126U}};

static volatile uint32_t tick_ms;
static volatile uint16_t last_count;
static volatile uint8_t  half_tick;
static uint32_t          ui_random_state;
static volatile uint16_t tone_selection;
static volatile bool     sequence_pending;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static void toggle_tone_output(void);
static void start_tone_output(void);
static void arm_compare(uint16_t channel, uint32_t interrupt, uint16_t delay_ticks);

// -----------------------------------------------------------------------------
// Timekeeping and runtime dispatch
// -----------------------------------------------------------------------------

void SysTick_Handler(void)
{
    sync_tick_ms();
    runtime_tick_isr(get_tick_ms());
}

void sync_tick_ms(void)
{
    /* SysTick can be pending after a flash operation. Serialize this sample
     * with the ISR so the same interval can only be counted once. */
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    uint16_t now = TIMER_CNT(TIMER1);
    /* TIMER1 ticks twice per millisecond. The 16-bit subtraction also works across
     * a counter wrap. Save an odd half tick for the next call so repeated updates
     * do not lose time. */
    uint32_t elapsed = (uint16_t)(now - last_count) + half_tick;
    last_count       = now;
    half_tick        = elapsed & 1U;
    tick_ms += elapsed / 2U;
    __set_PRIMASK(mask);
}

// -----------------------------------------------------------------------------
// System services
// -----------------------------------------------------------------------------

void system_reset(bool enter_bootloader)
{
    __disable_irq();
    /* Both commands use the same processor reset. A request in reserved RAM tells
     * the HID bootloader to stay in update mode. A normal reboot clears it. */
    wm_set_boot_request(enter_bootloader);
    /* CMSIS executes a DSB before requesting reset, completing both stores. */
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
// Dormant tone generator. TIMER2 is reserved for ADC triggering in fast mode.
// -----------------------------------------------------------------------------

void start_notification_tones(uint16_t selection)
{
    if (selection > 0U && selection <= sizeof tones / sizeof tones[0])
    {
        stop_alert_tone();
        tone_selection   = selection;
        sequence_pending = true;
        arm_compare(WM_ALERT_SEQUENCE_CHANNEL, TIMER_INT_CH2, 15000U);
    }
}

/* Sustained tone until explicitly stopped. */
void schedule_alert_tone(uint16_t selection)
{
    if (selection > 0U && selection <= sizeof tones / sizeof tones[0])
    {
        stop_alert_tone();
        tone_selection = selection;
        start_tone_output();
    }
}

void stop_alert_tone(void)
{
    timer_interrupt_disable(WM_COMPARE_TIMER, TIMER_INT_CH2);
    timer_interrupt_disable(WM_COMPARE_TIMER, TIMER_INT_CH1);
    gpio_bit_reset(WM_ALERT_OUTPUT_PORT, WM_ALERT_OUTPUT_PIN);
    sequence_pending = false;
}

/* Retain the generator without binding the TIMER2 interrupt vector. */
void notification_timer_event(void)
{
    if (timer_interrupt_flag_get(WM_COMPARE_TIMER, TIMER_INT_FLAG_CH1) == SET)
    {
        timer_interrupt_flag_clear(WM_COMPARE_TIMER, TIMER_INT_FLAG_CH1);
        toggle_tone_output();
    }
    if (timer_interrupt_flag_get(WM_COMPARE_TIMER, TIMER_INT_FLAG_CH2) == SET)
    {
        /* CH2 repeats every 40 ms. A notification lasts one period. */
        timer_interrupt_flag_clear(WM_COMPARE_TIMER, TIMER_INT_FLAG_CH2);
        if (sequence_pending)
        {
            sequence_pending = false;
            start_tone_output();
        }
        else
        {
            stop_alert_tone();
        }
    }
}

static void toggle_tone_output(void)
{
    static bool   high;
    const tone_t* tone     = &tones[tone_selection - 1U];
    uint16_t      duration = high ? tone->high_ticks : tone->low_ticks;
    gpio_bit_write(WM_ALERT_OUTPUT_PORT, WM_ALERT_OUTPUT_PIN, high ? SET : RESET);
    high = !high;

    /* Schedule from the previous match so IRQ latency cannot shift the pitch. */
    TIMER_CH1CV(WM_COMPARE_TIMER) = (TIMER_CH1CV(WM_COMPARE_TIMER) + duration) % COMPARE_PERIOD;
}

static void start_tone_output(void)
{
    arm_compare(WM_ALERT_TOGGLE_CHANNEL, TIMER_INT_CH1, 100U);
}

static void arm_compare(uint16_t channel, uint32_t interrupt, uint16_t delay_ticks)
{
    uint16_t match = (uint16_t)((TIMER_CNT(WM_COMPARE_TIMER) + delay_ticks) % COMPARE_PERIOD);
    timer_channel_output_pulse_value_config(WM_COMPARE_TIMER, channel, match);
    timer_interrupt_flag_clear(WM_COMPARE_TIMER, interrupt);
    timer_interrupt_enable(WM_COMPARE_TIMER, interrupt);
}
