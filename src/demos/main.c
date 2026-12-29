/* Photo firmware. The panel holds the selected image until another command. */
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
