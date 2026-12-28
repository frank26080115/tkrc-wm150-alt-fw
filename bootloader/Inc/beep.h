#ifndef WM150_BOOT_BEEP_H
#define WM150_BOOT_BEEP_H

/* HID feedback. Only the USB interrupt requests additional tones. */
#include "config.h"

#if WM_BOOT_BEEPS
void beep_init(void);
void beep_request(void);
int beep_poll(void);  /* Foreground. Nonzero while tones remain to play. */
void beep_shutdown(void);
#else
static inline void beep_init(void) {}
static inline void beep_request(void) {}
static inline int beep_poll(void) { return 0; }
static inline void beep_shutdown(void) {}
#endif

#endif
