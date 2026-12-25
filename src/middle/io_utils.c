/* GPIO transitions during splash and application startup. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "middle/io_utils.h"

#include "wm_hardware.h"

// -----------------------------------------------------------------------------
// Startup GPIO
// -----------------------------------------------------------------------------

void finish_splash(void)
{
    gpio_bit_reset(WM_SPLASH_OUTPUT_PORT, WM_SPLASH_OUTPUT_PIN);
}

void enable_startup_output(void)
{
    gpio_init(WM_STARTUP_OUTPUT_PORT, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, WM_STARTUP_OUTPUT_PIN);
}
