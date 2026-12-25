/* WM150 servo pulse generation on PA8 using TIMER0 channel 0 in PWM mode. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "middle/ppm.h"

#include "wm_hardware.h"

#include "gd32f10x_rcu.h"

// -----------------------------------------------------------------------------
// Servo output
// -----------------------------------------------------------------------------

void setup_pulse_timer0(void)
{
    timer_parameter_struct base;
    timer_oc_parameter_struct channel;
    timer_break_parameter_struct protection;

    /* A 1 MHz counter gives one tick per microsecond in each 20 ms frame. */
    rcu_periph_clock_enable(RCU_TIMER0);
    timer_deinit(WM_PULSE_OUTPUT_TIMER);
    timer_struct_para_init(&base);
    base.prescaler = WM_PULSE_OUTPUT_PRESCALER;
    base.period = WM_PULSE_OUTPUT_AUTO_RELOAD;
    timer_init(WM_PULSE_OUTPUT_TIMER, &base);

    /* Load the first pulse directly. Later writes latch on the next frame. */
    timer_channel_output_struct_para_init(&channel);
    timer_channel_output_config(WM_PULSE_OUTPUT_TIMER, WM_PULSE_OUTPUT_CHANNEL, &channel);
    timer_channel_output_mode_config(WM_PULSE_OUTPUT_TIMER, WM_PULSE_OUTPUT_CHANNEL,
                                     TIMER_OC_MODE_PWM0);
    set_pulse_width_us(WM_PULSE_OUTPUT_INITIAL_US);
    timer_channel_output_shadow_config(WM_PULSE_OUTPUT_TIMER, WM_PULSE_OUTPUT_CHANNEL,
                                       TIMER_OC_SHADOW_ENABLE);
    timer_break_struct_para_init(&protection);
    protection.breakpolarity = TIMER_BREAK_POLARITY_HIGH;
    timer_break_config(WM_PULSE_OUTPUT_TIMER, &protection);
    gpio_init(WM_PULSE_OUTPUT_PORT, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, WM_PULSE_OUTPUT_PIN);
}

void start_pulse_pwm(void)
{
    timer_channel_output_state_config(WM_PULSE_OUTPUT_TIMER, WM_PULSE_OUTPUT_CHANNEL,
                                      TIMER_CCX_ENABLE);
    timer_primary_output_config(WM_PULSE_OUTPUT_TIMER, ENABLE);
    timer_enable(WM_PULSE_OUTPUT_TIMER);
}

void set_pulse_width_us(uint16_t width_us)
{
    timer_channel_output_pulse_value_config(WM_PULSE_OUTPUT_TIMER, WM_PULSE_OUTPUT_CHANNEL,
                                            width_us);
}
