#ifndef WM150_SYS_UTILS_H
#define WM150_SYS_UTILS_H

/* System reset, millisecond timebase, notifications and low-voltage warning. */
#include "wm_common.h"

void system_reset(void);
uint32_t get_tick_ms(void);
void delay_ms(uint32_t milliseconds);

/* Shared by boot artwork and UI choices. Seed once from the initial ADC scan. */
void seed_ui_random(uint8_t seed);
uint32_t ui_random(void);

void start_notification_tones(uint16_t selection);
void set_voltage_alert(bool active);
void schedule_alert_tone(uint16_t selection);
void stop_alert_tone(void);

#endif /* WM150_SYS_UTILS_H */
