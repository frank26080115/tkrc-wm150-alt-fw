#ifndef WM150_TEST_GD32F10X_H
#define WM150_TEST_GD32F10X_H

/* Host substitutes for the CMSIS register accessors used by USB and FMC. */
#include <stdint.h>

#define BIT(n)                    (1U << (n))
#define BITS(low, high)           (BIT((high) + 1U) - BIT(low))
#define USBD_BASE                 0x40005C00U
#define USBD_RAM_BASE             0x40006000U
#define USBD_LP_CAN0_RX0_IRQn     20
#define REG32(addr)               (*mock_register(addr))
#define REG16(addr)               mock_read16(addr)

uint32_t *mock_register(uint32_t address);
uint16_t mock_read16(uint32_t address);

extern unsigned mock_clocks;
#define RCU_CRC  1U
#define RCU_USBD 2U
#define rcu_periph_clock_enable(periph) (mock_clocks |= (periph))
#define rcu_periph_clock_disable(periph) (mock_clocks &= ~(periph))
#define rcu_periph_reset_enable(periph) ((void)0)
#define rcu_periph_reset_disable(periph) ((void)0)
#define gpio_init(port, mode, speed, pins) ((void)0)
#define gpio_bit_reset(port, pin) ((void)0)
#define NVIC_ClearPendingIRQ(irq) ((void)0)
#define NVIC_EnableIRQ(irq) ((void)0)
#define NVIC_DisableIRQ(irq) ((void)0)

#endif
