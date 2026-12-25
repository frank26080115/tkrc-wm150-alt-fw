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

/* Main battery input on PA4. Match voltage_from_adc_mv() in the application,
 * including its integer rounding on the sum of 64 conversions. */
static inline int board_usb_powered(uint32_t voltage_sum)
{
    uint32_t mv = (((voltage_sum * 375U) >> 1) * 53U / 3U) >> 14;
    return mv < WM_BOOT_USB_THRESHOLD_MV;
}

int board_clock_init(void);
int board_entry_requested(void);
int board_pwm_pin_high(void);
void board_prepare_application(void);

#endif /* WM150_BOOT_BOARD_H */
