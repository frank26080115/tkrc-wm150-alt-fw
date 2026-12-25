#ifndef WM150_BOOT_H
#define WM150_BOOT_H

/* Foreground delays while the bootloader SysTick is running. */
#include <stdint.h>

void boot_delay_ms(uint32_t milliseconds);
void SysTick_Handler(void);

#endif
