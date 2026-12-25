/* WM150 startup, measurement interrupt and foreground display loop. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "main.h"

#include "calibration.h"
#include "cli.h"
#include "drawing.h"
#include "init.h"
#include "lcd.h"
#include "measurements.h"
#include "middle/adc.h"
#include "middle/flash.h"
#include "middle/io_utils.h"
#include "middle/ppm.h"
#include "screen.h"
#include "sys_utils.h"
#include "wm_hardware.h"

#include <stdatomic.h>

// -----------------------------------------------------------------------------
// Globals
// -----------------------------------------------------------------------------

static wm_calibration_t calibration;
static wm_config_t config;
static wm_meter_t meter;
static volatile bool sampling_enabled;
static volatile bool scan_failed;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static void wm_run(void);
static void initialize_current_filter_and_pwm(void);
static void sample_voltages_and_update_alert(void);
static void service_active_screen(bool redraw);
static void play_startup_tones(void);

// -----------------------------------------------------------------------------
// Main flow
// -----------------------------------------------------------------------------

int main(void)
{
    platform_initialize();
    cli_init();
    wm_run();

    /* A calibration run (or startup fault) leaves its last message visible. */
    for (;;)
    {
        cli_process();
        __WFI();
    }
}

static void wm_run(void)
{
    lcd_init_and_draw_splash();
    finish_splash();
    load_operating_config(&config);
    if (!start_sampling_and_load_calibration(&calibration))
    {
        return;
    }

    /* Finish any first-boot flash programming before enabling servo pulses. */
    if (!save_operating_config_if_pending(&config))
    {
        lcd_clear(0);
        lcd_draw_text_8x16(10, 100, "Config write failed", 0xFFFF, 0);
        return;
    }
    play_startup_tones();
    initialize_current_filter_and_pwm();
    delay_ms(1000);

    bool redraw = true;
    while (!scan_failed)
    {
        cli_process();
        sample_voltages_and_update_alert();
        service_active_screen(redraw);
        redraw = false;
        __WFI();
    }

    stop_alert_tone();
    lcd_clear(0);
    lcd_draw_text_8x16(10, 100, "ADC scan failed", 0xFFFF, 0);
}

// -----------------------------------------------------------------------------
// Sampling and PWM
// -----------------------------------------------------------------------------

void wm_periodic_tick(void)
{
    /* SysTick is already running during ADC setup and factory calibration. */
    if (!sampling_enabled)
    {
        return;
    }
    if (!adc_scan_healthy())
    {
        set_pulse_width_us(WM_PULSE_MIN_US);
        sampling_enabled = false;
        scan_failed = true;
        return;
    }

    uint32_t current = read_calibrated_current_ma(current_adc_sum(), &calibration);
    uint16_t pulse = pulse_width_from_adc_us(average_pulse_control_adc(), &calibration);
    sample_measurements(&meter, current, pulse);
    if (!meter.reading.startup_guard)
    {
        set_pulse_width_us(meter.reading.pulse_width_us);
    }
}

static void initialize_current_filter_and_pwm(void)
{
    enable_startup_output();
    delay_ms(500);
    uint32_t current = read_calibrated_current_ma(current_adc_sum(), &calibration);
    uint16_t pulse = pulse_width_from_adc_us(average_pulse_control_adc(), &calibration);
    initialize_current_filter(&meter, current, pulse);
    start_pulse_pwm();
    atomic_signal_fence(memory_order_release);
    sampling_enabled = true;
}

// -----------------------------------------------------------------------------
// Foreground services
// -----------------------------------------------------------------------------

static void sample_voltages_and_update_alert(void)
{
    static uint32_t last_sample;
    static wm_voltage_alert_t alert;

    uint32_t now = get_tick_ms();
    if (now - last_sample < 100U)
    {
        return;
    }
    last_sample = now;
    uint32_t voltage = voltage_from_adc_mv(voltage_adc_sum());
    uint32_t auxiliary = auxiliary_from_adc_mv(auxiliary_adc_sum());
    /* The SysTick callback reads the aligned 32-bit main voltage for power. */
    meter.reading.voltage_mv = voltage;
    meter.reading.aux_voltage_mv = auxiliary;
    if (update_voltage_alert(&alert, voltage, auxiliary, config.low_voltage_mv))
    {
        set_voltage_alert(alert.active);
    }
}

static void service_active_screen(bool redraw)
{
    static uint32_t last_refresh;
    static wm_measurements_t snapshot;

    /* Check the guard on every pass, even between display updates. */
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    bool released = release_startup_guard(&meter.reading);
    __set_PRIMASK(mask);

    redraw = redraw || released;
    uint32_t now = get_tick_ms();
    if (!redraw && now - last_refresh <= 40U)
    {
        return;
    }

    /* Keep TIMER2 responsive during the 1 KiB history copy. Only SysTick
     * can change the measurements here, so retry if it interrupted us. */
    do
    {
        now = get_tick_ms();
        atomic_signal_fence(memory_order_acquire);
        snapshot = meter.reading;
        atomic_signal_fence(memory_order_release);
    } while (get_tick_ms() != now);
    last_refresh = now;
    snapshot.elapsed_ms = now;

    if (redraw)
    {
        draw_measurement_screen(&snapshot);
    }
    else
    {
        update_measurement_screen(&snapshot);
    }
}

static void play_startup_tones(void)
{
    for (unsigned tone = 5; tone <= 7; ++tone)
    {
        start_notification_tones(tone);
        delay_ms(100);
    }
}
