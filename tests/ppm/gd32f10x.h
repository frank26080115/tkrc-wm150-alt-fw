#ifndef WM150_TEST_PPM_GD32F10X_H
#define WM150_TEST_PPM_GD32F10X_H

/* Back the vendor TIMER0 register macros with host memory. */
#include <stdint.h>

typedef enum { RESET, SET } FlagStatus;
typedef enum { DISABLE, ENABLE } ControlStatus;
typedef enum { ERROR, SUCCESS } ErrStatus;

#define BIT(n) (1U << (n))
#define BITS(low, high) (BIT((high) + 1U) - BIT(low))
#define TIMER_BASE 0U
#define GPIO_BASE 0x2000U
extern volatile uint32_t timer_registers[20];
#define REG32(addr) timer_registers[((addr) - TIMER0) / 4U]

extern uint32_t irq_mask;
#define __get_PRIMASK() irq_mask
#define __disable_irq() (irq_mask = 1U)
#define __set_PRIMASK(mask) (irq_mask = (mask))

#endif /* WM150_TEST_PPM_GD32F10X_H */
