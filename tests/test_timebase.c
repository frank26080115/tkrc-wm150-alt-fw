/* Run board startup and the real timekeeping/PRNG on host timer registers. */

#include "boot_request.h"
#include "init.h"
#include "middle/spi.h"
#include "runtime.h"
#include "sys_utils.h"
#include "wm_hardware.h"
#include "gd32f10x_rcu.h"

#include <assert.h>
#include <stdio.h>

// -----------------------------------------------------------------------------
// Fixtures and prototypes
// -----------------------------------------------------------------------------

volatile uint32_t registers[0x800U / 4U];
volatile uint32_t wm_boot_request[2];
uint32_t irq_mask;
static unsigned resets;
static uint64_t elapsed_ticks;
static unsigned callbacks;
static bool pb11_low, pb11_output, pulse_setup, display_setup, timer_clock;
static bool tick_configured, tick_ready;

void SysTick_Handler(void);
static void test_elapsed_time(void);
static void test_ui_choices(void);
static void test_boot_request(void);
static void advance_counter(uint16_t ticks);
static void unexpected_tone_event(uint32_t peripheral, uint32_t event);

// -----------------------------------------------------------------------------
// Startup and timekeeping
// -----------------------------------------------------------------------------

int main(void)
{
    platform_initialize();
    assert(pulse_setup && display_setup && tick_ready && pb11_output && pb11_low);
    assert(get_tick_ms() == 0U);
    test_elapsed_time();
    test_ui_choices();
    test_boot_request();
    assert(pb11_low && TIMER_CTL0(TIMER2) == 0U && TIMER_DMAINTEN(TIMER2) == 0U);
    puts("WM150 silent startup, timebase, UI seed and HID reset tests passed");
    return 0;
}

static void test_elapsed_time(void)
{
    advance_counter(2U);
    SysTick_Handler();
    assert(get_tick_ms() == 1U && callbacks == 1U);

    /* Flash delayed service for 41.5 ms. A pending SysTick must not charge
     * the same time again or deliver a burst of synthetic callbacks. */
    irq_mask = 1U;
    advance_counter(83U);
    sync_tick_ms();
    assert(irq_mask == 1U && get_tick_ms() == 42U && callbacks == 1U);
    irq_mask = 0U;
    SysTick_Handler();
    assert(get_tick_ms() == 42U && callbacks == 2U);

    /* The half tick plus the maximum 16-bit delta needs a 17-bit sum. */
    advance_counter(UINT16_MAX);
    SysTick_Handler();
    assert(get_tick_ms() == 42U + 32768U && callbacks == 3U);

    /* Accumulate nearly 49.7 days, then let a delay straddle ms wrap. */
    uint64_t target = (UINT32_MAX - 1ULL) * 2U;
    while (elapsed_ticks < target)
    {
        uint64_t delta = target - elapsed_ticks;
        advance_counter(delta > UINT16_MAX ? UINT16_MAX : (uint16_t)delta);
        sync_tick_ms();
        assert(irq_mask == 0U && get_tick_ms() == elapsed_ticks / 2U);
    }
    assert(callbacks == 3U);
    delay_ms(2U);  /* Includes the initial partial tick. */
    assert(get_tick_ms() == 1U && callbacks == 6U);
}

static void test_ui_choices(void)
{
    unsigned choices = 0;
    for (uint8_t seed = 0; seed < 32U; ++seed)
    {
        seed_ui_random(seed);
        uint32_t first = ui_random();
        uint32_t second = ui_random();
        assert(first != 0U && second != 0U);
        choices |= 1U << (2U * (first % 5U) + (second & 1U));
        seed_ui_random(seed);
        assert(ui_random() == first && ui_random() == second);
    }
    assert(choices == 0x3FFU);  /* Each of five images with both font sizes. */
}

static void test_boot_request(void)
{
    /* Exercise the actual application reset path and loader consumption. */
    system_reset(true);
    assert(resets == 1 && wm_take_boot_request(true));
    assert(!wm_take_boot_request(true)); /* Post-upload reset. */

    system_reset(true);
    assert(!wm_take_boot_request(false)); /* External or power reset. */
    assert(!wm_boot_request[0] && !wm_boot_request[1]);

    system_reset(true);
    wm_boot_request[1] ^= 1U;
    assert(!wm_take_boot_request(true)); /* Mismatched words. */
    system_reset(true);
    system_reset(false); /* Ordinary reboot clears any stale request. */
    assert(resets == 5 && !wm_take_boot_request(true));
}

// -----------------------------------------------------------------------------
// Simulated timer, interrupts and board startup
// -----------------------------------------------------------------------------

static void advance_counter(uint16_t ticks)
{
    elapsed_ticks += ticks;
    TIMER_CNT(TIMER1) = (uint16_t)elapsed_ticks;
}

void runtime_tick_isr(uint32_t now_ms)
{
    assert(!irq_mask && now_ms == get_tick_ms());
    assert(now_ms == (uint32_t)(elapsed_ticks / 2U));
    ++callbacks;
}

void __WFI(void)
{
    advance_counter(2U);
    SysTick_Handler();
}

void rcu_periph_clock_enable(rcu_periph_enum clock)
{
    assert(clock != RCU_TIMER2);
    if (clock == RCU_TIMER1)
    {
        timer_clock = true;
    }
}

void timer_deinit(uint32_t timer)
{
    assert(timer_clock && timer == TIMER1);
    TIMER_CNT(timer) = 0U;
}

void SysTick_Config(uint32_t cycles)
{
    assert(timer_clock && cycles == 72000U);
    assert(TIMER_PSC(TIMER1) == 35999U && TIMER_CAR(TIMER1) == UINT16_MAX);
    assert(TIMER_SWEVG(TIMER1) == TIMER_SWEVG_UPG && TIMER_CTL0(TIMER1) == TIMER_CTL0_CEN);
    tick_configured = true;
}

void NVIC_SetPriority(int irq, unsigned priority)
{
    assert(tick_configured && irq == SysTick_IRQn && priority == 0U);
    tick_ready = true;
}

void gpio_bit_reset(uint32_t port, uint32_t pins)
{
    if (port == GPIOB && (pins & GPIO_PIN_11))
    {
        pb11_low = true;
    }
}

void gpio_bit_set(uint32_t port, uint32_t pins)
{
    assert(port != GPIOB || !(pins & GPIO_PIN_11));
}

void gpio_init(uint32_t port, uint32_t mode, uint32_t speed, uint32_t pins)
{
    assert(speed == GPIO_OSPEED_50MHZ);
    if (port == GPIOB && (pins & GPIO_PIN_11))
    {
        assert(pb11_low && mode == GPIO_MODE_OUT_PP);
        pb11_output = true;
    }
}

void gpio_pin_remap_config(uint32_t remap, ControlStatus state)
{
    assert(remap == GPIO_SWJ_SWDPENABLE_REMAP && state == ENABLE);
}

void NVIC_SetPriorityGrouping(unsigned group) { assert(group == 3U); }
void NVIC_SystemReset(void)
{
    assert(irq_mask == 1);
    irq_mask = 0;
    ++resets;
}
void setup_pulse_timer0(void) { pulse_setup = true; }
void setup_display_spi1(void) { display_setup = true; }

// -----------------------------------------------------------------------------
// Any attempt to run the dormant tone generator is an error.
// -----------------------------------------------------------------------------

void timer_interrupt_enable(uint32_t timer, uint32_t irq)
{
    unexpected_tone_event(timer, irq);
}

void timer_interrupt_disable(uint32_t timer, uint32_t irq)
{
    unexpected_tone_event(timer, irq);
}

void timer_interrupt_flag_clear(uint32_t timer, uint32_t irq)
{
    unexpected_tone_event(timer, irq);
}

FlagStatus timer_interrupt_flag_get(uint32_t timer, uint32_t irq)
{
    unexpected_tone_event(timer, irq);
    return RESET;
}

void timer_channel_output_pulse_value_config(uint32_t timer, uint16_t channel, uint16_t pulse)
{
    (void)pulse;
    unexpected_tone_event(timer, channel);
}

void gpio_bit_write(uint32_t port, uint32_t pins, bit_status value)
{
    (void)value;
    unexpected_tone_event(port, pins);
}

static void unexpected_tone_event(uint32_t peripheral, uint32_t event)
{
    fprintf(stderr, "Unexpected tone event %u on peripheral %u\n", (unsigned)event,
            (unsigned)peripheral);
    assert(false);
}
