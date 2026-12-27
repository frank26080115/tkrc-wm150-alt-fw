/* Application entry. All delays and foreground work leave acquisition live. */
#include "main.h"

#include "init.h"
#include "runtime.h"
#include "wm_hardware.h"

int main(void)
{
    platform_initialize();
    runtime_boot();
    for (;;)
    {
        runtime_poll();
        __WFI();
    }
}
