#ifndef WM150_BOOT_SCREEN_H
#define WM150_BOOT_SCREEN_H

/* One static LCD frame for the HID loader. Normal application entry skips it. */
#include "config.h"

#if WM_BOOT_SCREEN
void boot_screen_show(void);
#else
static inline void boot_screen_show(void) {}
#endif

#endif
