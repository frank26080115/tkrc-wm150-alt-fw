/*
 * Execution reaches main after the processor has set up memory and the system clock. First we
 * prepare the board hardware, then start the meter and its USB console. Each trip through the
 * loop handles any work that is ready. The CPU can then sleep until an interrupt, such as a
 * timer tick or a new batch of measurements, wakes it for another pass.
 */
#include "main.h"

#include "init.h"
#include "runtime.h"
#include "wm_hardware.h"

int main(void)
{
    platform_initialize(); /* src/init.c */
    runtime_boot();        /* src/runtime.c */
    for (;;)
    {
        runtime_poll(); /* src/runtime.c */
        __WFI();        /* libs/CMSIS/core_cmInstr.h, wait for interrupt, sleep */
    }
}
