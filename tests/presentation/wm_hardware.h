#ifndef WM150_TEST_PRESENTATION_HARDWARE_H
#define WM150_TEST_PRESENTATION_HARDWARE_H

/* Capture the command/data and chip-select writes around each SPI word. */
#include <stdint.h>

#define WM_LCD_WIDTH     320U
#define WM_LCD_HEIGHT    240U
#define WM_LCD_CS_PORT   0U
#define WM_LCD_DC_PORT   0U
#define WM_LCD_CS_PIN    (1U << 12)
#define WM_LCD_DC_PIN    (1U << 2)
extern uint32_t gpio_set, gpio_clear;
#define GPIO_BOP(port) gpio_set
#define GPIO_BC(port)  gpio_clear

#endif /* WM150_TEST_PRESENTATION_HARDWARE_H */
