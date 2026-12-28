#ifndef WM150_BOOT_BOARD_H
#define WM150_BOOT_BOARD_H

#include <stdint.h>

/* GD32F103CBT6 boot clocks and the WM150's physical entry conditions. */
#define WM_BOOT_CORE_CLOCK_HZ 72000000U
#define WM_BOOT_ADC_SAMPLES 64U
#define WM_BOOT_USB_THRESHOLD_MV 2000U

/* Raw 12-bit ADC counts. Low counts correspond to the long-pulse knob end. */
#ifndef WM_BOOT_KNOB_MAX_ADC
#define WM_BOOT_KNOB_MAX_ADC 410U
#endif

/* PA4 only estimates USB-only power. Residual input charge can keep PA4
 * above the 2 V threshold after unplugging the battery. We also tested PA3
 * for VBUS detection. It stayed high on 24 V alone (see docs/bench-measurements.md).
 * Main battery input on PA4. Use the original nominal scale and integer
 * rounding on the sum of 64 conversions, independent of saved calibration. */
static inline int board_usb_powered(uint32_t voltage_sum)
{
    uint32_t mv = (((voltage_sum * 375U) >> 1) * 53U / 3U) >> 14;
    return mv < WM_BOOT_USB_THRESHOLD_MV;
}

int board_clock_init(void);
int board_entry_requested(void);
int board_pwm_pin_high(void);
void board_prepare_application(void);

/* Half-millisecond timebase independent of flash stalls. */
#define BOOT_TICKS_PER_MS 2U
void board_beep_init(void);
void board_beep_output(int on);
uint16_t board_beep_ticks(void);
void board_beep_shutdown(void);

#endif /* WM150_BOOT_BOARD_H */
