/*
 * This is the entry point for the separate firmware used to photograph the display. It starts
 * the panel and USB console so the operator can select a still image without connecting a
 * power supply or load to simulate measurements. The LCD keeps showing the selected picture
 * while the main loop waits for more commands.
 */
#include "demo_cli.h"
#include "init.h"
#include "screen/lcd.h"
#include "middle/io_utils.h"
#include "wm_hardware.h"

int main(void)
{
    /* Board init leaves PA8 as an input with the pulse timer stopped. */
    platform_initialize();
    demo_cli_init();
    lcd_init();
    enable_startup_output();
    demo_show(0);
    finish_splash();

    for (;;)
    {
        demo_cli_poll();
        __WFI();
    }
}

/* The shared SysTick handler keeps time for USB and LCD initialization. */
void runtime_tick_isr(uint32_t now_ms)
{
    (void)now_ms;
}
