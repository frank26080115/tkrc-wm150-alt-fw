#ifndef WM150_TEST_USB_GD32F10X_H
#define WM150_TEST_USB_GD32F10X_H

/* Native CMSIS substitutes. Keep the SDK's device, CDC and interrupt code. */
#include <stdint.h>

#define __IO volatile
#define __STATIC_INLINE static inline
#define BIT(n) (1U << (n))
#define BITS(low, high) (BIT((high) + 1U) - BIT(low))
typedef enum { RESET, SET } FlagStatus;
extern uint32_t usb_registers[32], packet_ram[256], uid[3];
#define USBD_BASE ((uintptr_t)usb_registers)
#define USBD_RAM_BASE ((uintptr_t)packet_ram)
#define REG32(addr) (*(volatile uint32_t *)(addr))

#define __get_PRIMASK() 0U
#define __disable_irq() ((void)0)
#define __set_PRIMASK(mask) ((void)(mask))
#define NVIC_SetPriority(irq, priority) ((void)0)
#define NVIC_ClearPendingIRQ(irq) ((void)0)
#define NVIC_EnableIRQ(irq) ((void)0)
#define gpio_init(port, mode, speed, pins) ((void)0)
#define gpio_bit_set(port, pin) ((void)0)
#define gpio_bit_reset(port, pin) ((void)0)
#define rcu_periph_clock_enable(clock) ((void)0)
#define rcu_periph_reset_enable(clock) ((void)0)
#define rcu_periph_reset_disable(clock) ((void)0)

#include "usbd_lld_regs.h"
#include "usbd_enum.h"

#undef DEVICE_ID1
#undef DEVICE_ID2
#undef DEVICE_ID3
#define DEVICE_ID1 (&uid[0])
#define DEVICE_ID2 (&uid[1])
#define DEVICE_ID3 (&uid[2])

/* RAM has no toggle-on-write bits. Acknowledging a packet also clears
 * the interrupt. The SETUP bit stays valid until the next transaction. */
#undef CLR
#undef USBD_EP_TX_STAT_SET
#undef USBD_EP_RX_STAT_SET
#undef USBD_EP_TX_ST_CLEAR
#undef USBD_EP_RX_ST_CLEAR
#define CLR(flag) (USBD_INTF &= ~INTF_##flag)
#define USBD_EP_TX_STAT_SET(ep, stat) \
    (USBD_EPxCS(ep) = (USBD_EPxCS(ep) & ~EPxCS_TX_STA) | (stat))
#define USBD_EP_RX_STAT_SET(ep, stat) \
    (USBD_EPxCS(ep) = (USBD_EPxCS(ep) & ~EPxCS_RX_STA) | (stat))
#define USBD_EP_TX_ST_CLEAR(ep) do { USBD_EPxCS(ep) &= ~EPxCS_TX_ST; USBD_INTF = 0; } while (0)
#define USBD_EP_RX_ST_CLEAR(ep) do { USBD_EPxCS(ep) &= ~EPxCS_RX_ST; USBD_INTF = 0; } while (0)

#endif /* WM150_TEST_USB_GD32F10X_H */
