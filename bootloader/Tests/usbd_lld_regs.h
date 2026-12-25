#ifndef WM150_TEST_USBD_REGS_H
#define WM150_TEST_USBD_REGS_H

/* Use the GD32 register layout. Ordinary RAM needs explicit status changes
 * in place of the peripheral's toggle-on-write and clear-on-zero bits. */
#include "../Libs/GD32F10x_usbd_library/usbd/Include/usbd_lld_regs.h"

#undef CLR
#undef USBD_EP_TX_STAT_SET
#undef USBD_EP_RX_STAT_SET
#undef USBD_EP_TX_ST_CLEAR
#undef USBD_EP_RX_ST_CLEAR
#undef USBD_TX_DTG_CLEAR

#define CLR(flag) (USBD_INTF &= ~INTF_##flag)
#define USBD_EP_TX_STAT_SET(ep, stat) \
    (USBD_EPxCS(ep) = (USBD_EPxCS(ep) & ~EPxCS_TX_STA) | (stat))
#define USBD_EP_RX_STAT_SET(ep, stat) \
    (USBD_EPxCS(ep) = (USBD_EPxCS(ep) & ~EPxCS_RX_STA) | (stat))
#define USBD_TX_DTG_CLEAR(ep) (USBD_EPxCS(ep) &= ~EPxCS_TX_DTG)
#define USBD_EP_TX_ST_CLEAR(ep) clear_transfer(ep, EPxCS_TX_ST)
#define USBD_EP_RX_ST_CLEAR(ep) clear_transfer(ep, EPxCS_RX_ST | EPxCS_SETUP)

static inline void clear_transfer(unsigned ep, uint32_t mask)
{
    USBD_EPxCS(ep) &= ~mask;
    if (!(USBD_EPxCS(ep) & (EPxCS_TX_ST | EPxCS_RX_ST)))
    {
        USBD_INTF = 0;
    }
}

#endif
