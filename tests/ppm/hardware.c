/* Host GPIOA and TIMER0 substitutes for the production servo driver. */

#include "hardware.h"
#include "gd32f10x_rcu.h"

#include <assert.h>

// -----------------------------------------------------------------------------
// Simulation state
// -----------------------------------------------------------------------------

volatile uint32_t timer_registers[20];
uint32_t irq_mask;
unsigned ppm_mock_starts, ppm_mock_first_compare;
bool ppm_mock_fail_start;
bool ppm_mock_external_high;
static bool gpio_clock, timer_clock, gpio_low;
static unsigned pin_mode;

void ppm_mock_reset(void)
{
    gpio_clock = timer_clock = gpio_low = ppm_mock_fail_start = false;
    ppm_mock_external_high = false;
    ppm_mock_starts = ppm_mock_first_compare = irq_mask = pin_mode = 0;
}

void ppm_mock_advance(uint32_t us)
{
    if (TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN)
    {
        TIMER_CNT(TIMER0) = (TIMER_CNT(TIMER0) + us) % 20000U;
    }
}

bool ppm_mock_low(void)
{
    if (ppm_mock_input())
    {
        return !ppm_mock_external_high;
    }
    return gpio_low && pin_mode == GPIO_MODE_OUT_PP;
}

bool ppm_mock_input(void)
{
    return pin_mode == GPIO_MODE_IPD;
}

// -----------------------------------------------------------------------------
// GPIO and timer control
// -----------------------------------------------------------------------------

void gpio_init(uint32_t port, uint32_t mode, uint32_t speed, uint32_t pin)
{
    assert(gpio_clock && port == GPIOA && pin == GPIO_PIN_8);
    assert(speed == GPIO_OSPEED_50MHZ);
    assert(mode == GPIO_MODE_IPD || !ppm_mock_external_high);
    pin_mode = mode;
    if (mode == GPIO_MODE_AF_PP)
    {
        assert(TIMER_SWEVG(TIMER0) == TIMER_SWEVG_UPG && TIMER_CTL0(TIMER0) == 0);
        assert(TIMER_CNT(TIMER0) == 19999 && TIMER_CHCTL2(TIMER0) == TIMER_CHCTL2_CH0EN);
        assert(TIMER_CCHP(TIMER0) == TIMER_CCHP_POEN);
        ppm_mock_first_compare = TIMER_CH0CV(TIMER0);
        ++ppm_mock_starts;
        gpio_low = false;
        if (ppm_mock_fail_start)
        {
            TIMER_CCHP(TIMER0) = 0;
        }
    }
    else if (mode != GPIO_MODE_IPD)
    {
        assert(ppm_mock_low());
    }
}

FlagStatus gpio_input_bit_get(uint32_t port, uint32_t pin)
{
    assert(gpio_clock && port == GPIOA && pin == GPIO_PIN_8 && ppm_mock_input());
    return ppm_mock_external_high ? SET : RESET;
}

void gpio_bit_reset(uint32_t port, uint32_t pin)
{
    assert(gpio_clock && port == GPIOA && pin == GPIO_PIN_8);
    gpio_low = true;
}

void timer_deinit(uint32_t timer)
{
    assert(timer_clock && timer == TIMER0);
    for (unsigned i = 0; i < sizeof(timer_registers) / sizeof(timer_registers[0]); ++i)
    {
        timer_registers[i] = 0;
    }
}

void rcu_periph_clock_enable(rcu_periph_enum clock)
{
    if (clock == RCU_GPIOA)
    {
        gpio_clock = true;
    }
    else
    {
        assert(clock == RCU_TIMER0);
        timer_clock = true;
    }
}
