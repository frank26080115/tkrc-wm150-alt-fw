/* WM150 board startup in the order used by wm_firmware_main (0x0800F0DC). */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "init.h"

#include "middle/adc.h"
#include "middle/ppm.h"
#include "middle/spi.h"
#include "platform/system_clock.h"
#include "wm_hardware.h"

#include "gd32f10x_rcu.h"

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static void setup_board_gpio(void);
static void setup_compare_timer2(void);

// -----------------------------------------------------------------------------
// Main Flow
// -----------------------------------------------------------------------------

void platform_initialize(void)
{
    NVIC_SetPriorityGrouping(3U);
    /* SystemInit has checked the bootloader's 72 MHz clock or started it
     * from scratch. SysTick is always owned and restarted by the app. */
    SysTick_Config(SystemCoreClock / 1000U);
    NVIC_SetPriority(SysTick_IRQn, 0U);
    setup_board_gpio();
    rcu_periph_clock_enable(RCU_DMA0);
    setup_adc0_scan();
    setup_pulse_timer0();
    setup_display_spi1();
    setup_compare_timer2();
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

    /* Set output latches before switching the pins to push-pull mode. */
    gpio_bit_reset(WM_LCD_DC_PORT, WM_LCD_DC_PIN);
    gpio_bit_reset(WM_ALERT_OUTPUT_PORT, WM_ALERT_OUTPUT_PIN);
    gpio_bit_set(WM_LCD_CS_PORT, WM_LCD_CS_PIN);
    gpio_bit_set(WM_SPLASH_OUTPUT_PORT, WM_SPLASH_OUTPUT_PIN);
    gpio_init(GPIOB, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ,
              WM_LCD_DC_PIN | WM_LCD_CS_PIN | WM_ALERT_OUTPUT_PIN);
    gpio_init(WM_SPLASH_OUTPUT_PORT, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, WM_SPLASH_OUTPUT_PIN);
    gpio_init(WM_BOARD_INPUT_PORT, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, WM_BOARD_INPUT_PIN);
}

static void setup_compare_timer2(void)
{
    timer_parameter_struct base;
    timer_oc_parameter_struct channel;

    rcu_periph_clock_enable(RCU_TIMER2);
    timer_deinit(WM_COMPARE_TIMER);
    timer_struct_para_init(&base);
    base.prescaler = WM_COMPARE_TIMER_PRESCALER;
    base.period = WM_COMPARE_TIMER_AUTO_RELOAD;
    timer_init(WM_COMPARE_TIMER, &base);

    /* Free-running 1.5 MHz counter. The two matches only generate IRQs. */
    timer_channel_output_struct_para_init(&channel);
    channel.outputstate = TIMER_CCX_ENABLE;
    timer_channel_output_config(WM_COMPARE_TIMER, WM_ALERT_TOGGLE_CHANNEL, &channel);
    timer_channel_output_config(WM_COMPARE_TIMER, WM_ALERT_SEQUENCE_CHANNEL, &channel);
    NVIC_SetPriority(WM_COMPARE_TIMER_IRQ, 0U);
    NVIC_EnableIRQ(WM_COMPARE_TIMER_IRQ);
    timer_enable(WM_COMPARE_TIMER);
}
