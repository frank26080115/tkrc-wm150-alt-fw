#ifndef WM150_TEST_ADC_GD32F10X_H
#define WM150_TEST_ADC_GD32F10X_H

/* ADC0 and ADC1 have separate register banks 0x400 bytes apart. */
#include <stdint.h>

typedef enum { RESET, SET } FlagStatus;
typedef enum { DISABLE, ENABLE } ControlStatus;
#define BIT(n) (1U << (n))
#define BITS(low, high) (BIT((high) + 1U) - BIT(low))
#define GET_BITS(value, low, high) (((value) & BITS(low, high)) >> (low))
#define ADC_BASE 0U
#define TIMER_BASE 0x1000U
#define GPIO_BASE 0x2000U
extern volatile uint32_t adc_registers[2][32], timer_registers[32];
#define REG32(addr) ((addr) >= TIMER_BASE ? timer_registers : adc_registers[(addr) / 0x400U])[((addr) % 0x400U) / 4U]

enum { RCU_ADC0, RCU_ADC1, RCU_TIMER2, RCU_ADC0RST, RCU_ADC1RST, RCU_ADC2RST, DMA0_Channel0_IRQn };
void rcu_periph_clock_enable(unsigned clock);
void rcu_periph_reset_enable(unsigned reset);
#define rcu_periph_reset_disable(reset) ((void)(reset))

extern unsigned irq_mask, irq_priority, irq_enabled, irq_pending;
#define __get_PRIMASK() irq_mask
#define __disable_irq() (irq_mask = 1U)
#define __set_PRIMASK(mask) (irq_mask = (mask))
#define NVIC_SetPriority(irq, priority) (irq_priority = (priority))
#define NVIC_DisableIRQ(irq) (irq_enabled = 0U)
#define NVIC_ClearPendingIRQ(irq) (irq_pending = 0U)
#define NVIC_EnableIRQ(irq) (irq_enabled = 1U)

#endif /* WM150_TEST_ADC_GD32F10X_H */
