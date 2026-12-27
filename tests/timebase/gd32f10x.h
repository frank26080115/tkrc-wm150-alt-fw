#ifndef WM150_TEST_TIMEBASE_GD32F10X_H
#define WM150_TEST_TIMEBASE_GD32F10X_H

/* Supply the SDK's timer and GPIO headers with host register storage and
 * observable CMSIS operations. TIMER1 and TIMER2 fit in this address range. */
#include <stdint.h>

#define GD32F10X_MD
typedef enum { DISABLE, ENABLE } ControlStatus;
typedef enum { RESET, SET } FlagStatus;
typedef enum { ERROR, SUCCESS } ErrStatus;
#define BIT(n) (1U << (n))
#define BITS(low, high) (BIT((high) + 1U) - BIT(low))
#define TIMER_BASE 0U
#define GPIO_BASE 0x2000U
extern volatile uint32_t registers[0x800U / 4U];
#define REG32(addr) registers[(addr) / 4U]

enum { SysTick_IRQn = -1 };
extern uint32_t irq_mask;
#define __get_PRIMASK() irq_mask
#define __disable_irq() (irq_mask = 1U)
#define __set_PRIMASK(mask) (irq_mask = (mask))
void __WFI(void);
void SysTick_Config(uint32_t cycles);
void NVIC_SetPriorityGrouping(unsigned group);
void NVIC_SetPriority(int irq, unsigned priority);
void NVIC_SystemReset(void);

#endif /* WM150_TEST_TIMEBASE_GD32F10X_H */
