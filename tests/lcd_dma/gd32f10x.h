#ifndef WM150_LCD_DMA_TEST_DEVICE_H
#define WM150_LCD_DMA_TEST_DEVICE_H

/* Mock the MCU register bus below the real GD32 SPI, DMA and GPIO headers. */
#include <stdint.h>

typedef enum { RESET, SET } FlagStatus;
typedef enum { DISABLE, ENABLE } ControlStatus;
typedef enum { ERROR, SUCCESS } ErrStatus;
#define BIT(n) (1U << (n))
#define BITS(low, high) (BIT((high) + 1U) - BIT(low))
#define SPI_BASE 0U
#define DMA_BASE 0x100U
#define GPIO_BASE 0x200U
#define REG32(addr) (*mock_reg(addr))

enum { RCU_SPI1, RCU_DMA0, RCU_SPI0RST, RCU_SPI1RST, RCU_SPI2RST, CK_SYS, DMA0_Channel4_IRQn };
volatile uint32_t *mock_reg(unsigned addr);
void rcu_periph_clock_enable(unsigned clock);
void rcu_periph_reset_enable(unsigned reset);
void rcu_periph_reset_disable(unsigned reset);
uint32_t rcu_clock_freq_get(unsigned clock);
void NVIC_SetPriority(unsigned irq, unsigned priority);
void NVIC_EnableIRQ(unsigned irq);
void NVIC_DisableIRQ(unsigned irq);
void NVIC_ClearPendingIRQ(unsigned irq);

#endif /* WM150_LCD_DMA_TEST_DEVICE_H */
