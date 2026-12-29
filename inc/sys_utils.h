#ifndef WM150_SYS_UTILS_H
#define WM150_SYS_UTILS_H

/* System reset, millisecond timebase and UI helpers. */
#include <stdbool.h>
#include <stdint.h>

/* Request HID entry once, or use normal bootloader entry checks. */
void     system_reset(bool enter_bootloader);
uint32_t get_tick_ms(void);
/* Reconcile elapsed time after a flash stall without replaying callbacks.
 * Read TIMER1 at least once per 32.768 s, normally on every SysTick. */
void sync_tick_ms(void);
void delay_ms(uint32_t milliseconds);

/* Shared by boot artwork and UI choices. Seed once from the initial ADC scan. */
void     seed_ui_random(uint8_t seed);
uint32_t ui_random(void);

/* Dormant. PB11 stays low and no TIMER2 vector calls the event handler. */
void start_notification_tones(uint16_t selection);
void schedule_alert_tone(uint16_t selection);
void stop_alert_tone(void);
void notification_timer_event(void);

#endif /* WM150_SYS_UTILS_H */
