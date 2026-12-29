/*
 * Before the meter can take readings or draw on the display, the processor needs to know which
 * pins to drive and which peripherals to run. This file sets the initial pin states, prepares
 * the servo timer and display bus, and starts the clock used to measure elapsed time.
 * Preparing the timer leaves the servo output disabled until the application checks the pin.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "init.h"

#include "middle/ppm.h"
#include "middle/spi.h"
#include "platform/system_clock.h"
#include "wm_hardware.h"

#include "gd32f10x_rcu.h"

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static void setup_board_gpio(void);
static void setup_timebase(void);

// -----------------------------------------------------------------------------
// Main Flow
// -----------------------------------------------------------------------------

void platform_initialize(void)
{
    NVIC_SetPriorityGrouping(3U);
    setup_board_gpio();
    rcu_periph_clock_enable(RCU_DMA0);
    setup_pulse_timer0();
    setup_timebase();
    setup_display_spi1();
}

// -----------------------------------------------------------------------------
// Board and peripheral setup
// -----------------------------------------------------------------------------

static void setup_board_gpio(void)
{
    rcu_periph_clock_enable(RCU_AF);
    rcu_periph_clock_enable(RCU_GPIOD);
    rcu_periph_clock_enable(RCU_GPIOA);
    rcu_periph_clock_enable(RCU_GPIOB);

    /* Release PA15 and PB4 from JTAG, keeping PA13/PA14 available for SWD. */
    gpio_pin_remap_config(GPIO_SWJ_SWDPENABLE_REMAP, ENABLE);

    /* Set output latches before switching the pins to push-pull mode.
     * PB11 stays low. No tone timer or compare interrupts are started. */
    gpio_bit_reset(WM_LCD_DC_PORT, WM_LCD_DC_PIN);
    gpio_bit_reset(WM_ALERT_OUTPUT_PORT, WM_ALERT_OUTPUT_PIN);
    gpio_bit_set(WM_LCD_CS_PORT, WM_LCD_CS_PIN);
    gpio_bit_set(WM_SPLASH_OUTPUT_PORT, WM_SPLASH_OUTPUT_PIN);
    gpio_init(GPIOB, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, WM_LCD_DC_PIN | WM_LCD_CS_PIN | WM_ALERT_OUTPUT_PIN);
    gpio_init(WM_SPLASH_OUTPUT_PORT, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, WM_SPLASH_OUTPUT_PIN);
    gpio_init(WM_BOARD_INPUT_PORT, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, WM_BOARD_INPUT_PIN);
}

static void setup_timebase(void)
{
    /* SystemInit verifies the loader's 72 MHz clock or starts it from scratch.
     * TIMER1 runs at 2 x APB1 (72 MHz), divided by 36000 for 0.5 ms ticks.
     * It keeps counting through flash stalls that coalesce SysTick events. */
    rcu_periph_clock_enable(RCU_TIMER1);
    timer_deinit(TIMER1);
    TIMER_PSC(TIMER1)   = 35999U;
    TIMER_CAR(TIMER1)   = UINT16_MAX;
    TIMER_SWEVG(TIMER1) = TIMER_SWEVG_UPG;
    TIMER_CTL0(TIMER1)  = TIMER_CTL0_CEN;

    SysTick_Config(SystemCoreClock / 1000U);
    NVIC_SetPriority(SysTick_IRQn, 0U);
}
