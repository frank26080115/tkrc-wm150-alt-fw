/* Interim numeric meter using the stock text primitives. Run 3 replaces
 * this synchronous view with the two layouts and scheduled plot transfers. */

// -----------------------------------------------------------------------------
// Includes and function prototypes
// -----------------------------------------------------------------------------

#include "screen.h"

#include "drawing.h"
#include "lcd.h"
#include "runtime.h"
#include "sys_utils.h"

#define WHITE  0xFFFFU
#define RED    0xF800U

static void draw_number(int y, uint32_t value, const char *unit, uint16_t color);

// -----------------------------------------------------------------------------
// Foreground display
// -----------------------------------------------------------------------------

void screen_meter(bool first)
{
    static uint32_t last_ms;
    static bool fault;
    if (!first && get_tick_ms() - last_ms < 200U && ppm_status().fault == fault)
    {
        return;
    }
    if (first)
    {
        lcd_clear(0);
    }
    wm_runtime_snapshot_t frame;
    runtime_snapshot(&frame);
    last_ms = frame.now_ms;
    fault = frame.pwm.fault;
    if (frame.meter.fresh)
    {
        wm_live_values_t values = wm_live_values(&frame.meter);
        draw_number(25, values.voltage_mv, "mV", 0xFFE0);
        draw_number(55, values.current_ma, "mA", 0x46FF);
        draw_number(85, values.power_mw, "mW", 0xF81F);
    }
    else
    {
        lcd_fill_rect(88, 25, 224, 100, 0);
        lcd_draw_text_8x16(96, 55, "ADC wait", WHITE, 0);
    }
    draw_number(125, frame.meter.charge_ma_us / WM_MA_US_PER_MAH, "mAh", WHITE);
    draw_number(155, frame.elapsed_ms / 1000U, "s", WHITE);
    if (fault)
    {
        lcd_draw_text_8x16(96, 185, "   PWM OFF   ", RED, 0);
    }
    else
    {
        draw_number(185, frame.pwm.width_us, "us", WHITE);
    }
}

void screen_fast(void)
{
    lcd_clear(0);
    lcd_draw_text_8x16(104, 112, "PC STREAM MODE", WHITE, 0);
}

bool screen_idle(void)
{
    return true;  /* All transfers finish before the drawing call returns. */
}

static void draw_number(int y, uint32_t value, const char *unit, uint16_t color)
{
    char digits[] = "          ";
    unsigned pos = sizeof(digits) - 1;
    do
    {
        digits[--pos] = '0' + value % 10U;
        value /= 10U;
    } while (value);
    lcd_draw_text_8x16(96, y, digits, color, 0);
    lcd_draw_text_8x16(184, y, unit, color, 0);
}
