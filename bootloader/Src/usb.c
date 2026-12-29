/*
* STM32 HID Bootloader - USB HID bootloader for STM32F10X
* Copyright (c) 2018 Bruno Freitas - bruno@brunofreitas.com
*
* This program is free software: you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation, either version 3 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with this program.  If not, see <http://www.gnu.org/licenses/>.
*
* Modified January 2019
*	by Michel Stempin <michel.stempin@wanadoo.fr>
*	Cleanup and optimizations
*
*/

/*
 * When the meter connects to a PC in update mode, the PC asks what kind of USB device it is
 * and how to communicate with it. This file answers those requests and moves messages through
 * the processor's USB hardware. It passes firmware update reports to hid.c and sends the
 * resulting replies back to the PC.
 */

#include "usb.h"

#include "boot.h"
#include "config.h"
#include "hid.h"
#include "usbd_lld_regs.h"

// -----------------------------------------------------------------------------
// Packet memory and control states
// -----------------------------------------------------------------------------

/* Addresses are byte offsets in the dedicated USB RAM. The CPU sees one
 * 16-bit packet word in each 32-bit slot. Keep the first 64 bytes for BTABLE. */
#define EP0_TX_ADDR      0x40U
#define EP0_RX_ADDR      0x80U
#define EP1_TX_ADDR      0xC0U
#define EP0_RX_CAPACITY  (EPRCNT_BLKSIZ | (1U << RXCNT_OFFSET)) /* Two 32-byte blocks. */
#define PMA(offset)      REG32(USBD_RAM + 2U * (offset))
#define BTABLE_TX(ep)    PMA(8U * (ep))
#define BTABLE_COUNT(ep) PMA(8U * (ep) + 2U)
#define BTABLE_RX(ep)    PMA(8U * (ep) + 4U)
#define BTABLE_SIZE(ep)  PMA(8U * (ep) + 6U)

_Static_assert(USB_EP0_SIZE == 64U, "EP0 buffer size and RX block count must match");
_Static_assert(USBD_LP_CAN0_RX0_IRQn == 20, "Check the USB vector in startup.s");

/* A USB control request can span several interrupts. state records what
 * the NEXT packet on endpoint 0 means. OUT is from the PC to the meter.
 * For example, SET_REPORT first announces that a report is coming.
 * REPORT_OUT tells control_received() to treat the next packet as data.
 * Only after that transfer finishes can the loader send a page reply. */
typedef enum
{
    IDLE,              /* No follow-up action pending. */
    REPORT_OUT,        /* Expect the report ID saved in pending_value. */
    STATUS_OUT,        /* The PC owes us an empty packet after reading data. */
    SET_ADDRESS,       /* Apply pending_value after replying at the old address. */
    SET_CONFIGURATION, /* Enable or disable the HID endpoint after the reply. */
    SEND_ACK,          /* Send the START or page acknowledgement on endpoint 1. */
    SEND_FINISH_ACK    /* The final reply must reach the PC before reset. */
} control_state_t;

static volatile int upload_finished;
static int reboot_after_ack;
static control_state_t state;
static uint8_t pending_value;
static volatile uint8_t configuration;
static uint8_t idle_rate;

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static void USB_Reset(void);
static void control_received(uint32_t flags);
static void control_sent(void);
static void handle_setup(const uint8_t *setup);
static void handle_report(const uint8_t *data, uint16_t length);
static void configure_endpoint(uint8_t value);
static void send_packet(unsigned ep, const uint8_t *data, unsigned length);
static void receive_packet(uint8_t *data, unsigned length);
static void disconnect_bus(void);
static void stall_control(void);
static uint16_t le16(const uint8_t *p);

// -----------------------------------------------------------------------------
// Connection and interrupt dispatch
// -----------------------------------------------------------------------------

void USB_Init(void)
{
    upload_finished = 0;
    disconnect_bus();
    rcu_periph_clock_enable(RCU_USBD);
    rcu_periph_reset_enable(RCU_USBDRST);
    rcu_periph_reset_disable(RCU_USBDRST);
    USBD_CTL = CTL_SETRST;
    boot_delay_ms(1);
    USBD_CTL = 0;
    USBD_INTF = 0;
    USB_Reset();

    NVIC_ClearPendingIRQ(USBD_LP_CAN0_RX0_IRQn);
    NVIC_EnableIRQ(USBD_LP_CAN0_RX0_IRQn);
    USBD_CTL = CTL_RSTIE | CTL_STIE;
    gpio_init(GPIOA, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ, GPIO_PIN_11 | GPIO_PIN_12);
}

void USBD_LP_CAN0_RX0_IRQHandler(void)
{
    for (;;)
    {
        uint32_t flags = USBD_INTF;
        if (flags & INTF_RSTIF)
        {
            CLR(RSTIF);
            USB_Reset();
            continue;
        }
        if (!(flags & INTF_STIF))
        {
            return;
        }

        /* STIF is read-only. Clear the endpoint's completion flag instead.
         * Finish the previous IN before accepting a new SETUP on EP0. */
        unsigned ep = flags & INTF_EPNUM;
        if (ep > 1U)
        {
            USB_Reset();
            continue;
        }
        uint32_t status = USBD_EPxCS(ep);
        if (status & EPxCS_TX_ST)
        {
            USBD_EP_TX_ST_CLEAR(ep);
            if (ep == 0)
            {
                control_sent();
                /* A control IN may leave both directions NAKed. Accept
                 * the OUT status or next SETUP unless one already arrived. */
                if (!(USBD_EPxCS(0) & EPxCS_RX_ST))
                {
                    USBD_EP_RX_STAT_SET(0, EPRX_VALID);
                }
            }
            else if (reboot_after_ack)
            {
                /* EP1 IN is complete. The host has received the commit ACK. */
                reboot_after_ack = 0;
                upload_finished = 1;
            }
        }
        if (status & EPxCS_RX_ST)
        {
            USBD_EP_RX_ST_CLEAR(ep);
            if (ep == 0)
            {
                control_received(status);
            }
        }
    }
}

void USB_Shutdown(void)
{
    NVIC_DisableIRQ(USBD_LP_CAN0_RX0_IRQn);
    USBD_CTL = CTL_SETRST | CTL_CLOSE;
    USBD_INTF = 0;
    NVIC_ClearPendingIRQ(USBD_LP_CAN0_RX0_IRQn);
    rcu_periph_clock_disable(RCU_USBD);
    disconnect_bus();
    gpio_init(GPIOA, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ, GPIO_PIN_12);
}

int USB_Configured(void)
{
    return configuration != 0;
}

int USB_UploadFinished(void)
{
    return upload_finished;
}

// -----------------------------------------------------------------------------
// Control endpoint
// -----------------------------------------------------------------------------

static void USB_Reset(void)
{
    state = IDLE;
    idle_rate = 0;
    USBD_BADDR = 0;
    BTABLE_TX(0) = EP0_TX_ADDR;
    BTABLE_RX(0) = EP0_RX_ADDR;
    BTABLE_COUNT(0) = 0;
    BTABLE_SIZE(0) = EP0_RX_CAPACITY;

    /* Clear old toggles by writing their current values. Successful
     * transfer flags clear on zero. Reset also abandons any partial upload. */
    for (unsigned ep = 0; ep < 8; ++ep)
    {
        uint32_t toggles = EPxCS_TX_DTG | EPxCS_RX_DTG | EPxCS_TX_STA | EPxCS_RX_STA;
        USBD_EPxCS(ep) = (USBD_EPxCS(ep) & toggles) | ep;
    }
    USBD_EPxCS(0) = EP_CONTROL | EPRX_VALID | EPTX_NAK;
    configure_endpoint(0);
    USBD_DADDR = DADDR_USBEN;
}

static void control_received(uint32_t flags)
{
    uint8_t packet[USB_EP0_SIZE];
    unsigned count = BTABLE_SIZE(0) & EPRCNT_CNT;
    if (count > sizeof(packet))
    {
        stall_control();
        return;
    }
    receive_packet(packet, count);
    BTABLE_SIZE(0) = EP0_RX_CAPACITY;

    if ((flags & EPxCS_SETUP) && count == 8U)
    {
        state = IDLE;
        /* A fresh SETUP also starts a new transfer after a STALL. */
        USBD_EP_TX_STAT_SET(0, EPTX_NAK);
        USBD_EP_RX_STAT_SET(0, EPRX_NAK);
        handle_setup(packet);
    }
    else if (!(flags & EPxCS_SETUP) && state == REPORT_OUT)
    {
        handle_report(packet, count);
    }
    else if (state == STATUS_OUT && count == 0)
    {
        state = IDLE;
    }
    else
    {
        stall_control();
    }
    if ((USBD_EPxCS(0) & EPxCS_RX_STA) != EPRX_STALL)
    {
        USBD_EP_RX_STAT_SET(0, EPRX_VALID);
    }
}

static void handle_setup(const uint8_t *setup)
{
    /* Dispatch by both bmRequestType and bRequest. SET_CONFIGURATION
     * and the HID SET_REPORT request share request number 9. */
    uint16_t request = ((uint16_t)setup[0] << 8) | setup[1];
    uint16_t value = le16(setup + 2);
    uint16_t index = le16(setup + 4);
    uint16_t length = le16(setup + 6);
    const uint8_t *descriptor;
    uint8_t response[HID_INPUT_SIZE] = {0};
    unsigned size = 0;

    switch (request)
    {
    case 0x8006: /* GET_DESCRIPTOR, device */
    case 0x8106: /* GET_DESCRIPTOR, HID interface */
        if ((request == 0x8106) != (value == 0x2100 || value == 0x2200) ||
            (request == 0x8106 && index != 0))
        {
            break;
        }
        size = hid_descriptor(value, &descriptor);
        if (size && size < USB_EP0_SIZE && length)
        {
            state = STATUS_OUT;
            send_packet(0, descriptor, size < length ? size : length);
            return;
        }
        break;

    case 0x0005: /* SET_ADDRESS */
        if (value <= 127U && !index && !length && !configuration)
        {
            pending_value = (uint8_t)value;
            state = SET_ADDRESS;
            send_packet(0, 0, 0);
            return;
        }
        break;

    case 0x0009: /* SET_CONFIGURATION */
        if (value <= 1U && !index && !length)
        {
            pending_value = (uint8_t)value;
            state = SET_CONFIGURATION;
            send_packet(0, 0, 0);
            return;
        }
        break;

    case 0x8008: /* GET_CONFIGURATION */
        response[0] = configuration;
        size = 1;
        break;
    case 0x8000: /* GET_STATUS, self-powered device */
        response[0] = 1;
        size = 2;
        break;
    case 0x8100: /* GET_STATUS, interface */
        size = 2;
        break;
    case 0x8200: /* GET_STATUS, endpoint */
        if (index == 0x81U && configuration)
        {
            response[0] = (USBD_EPxCS(1) & EPxCS_TX_STA) == EPTX_STALL;
            index = 0;
        }
        else if (index == 0x80U)
        {
            index = 0;
        }
        size = 2;
        break;
    case 0x0201: /* CLEAR_FEATURE, endpoint halt */
    case 0x0203: /* SET_FEATURE, endpoint halt */
        if (configuration && index == 0x81U && !value && !length)
        {
            if (request == 0x0201)
            {
                USBD_TX_DTG_CLEAR(1);
                USBD_EP_TX_STAT_SET(1, EPTX_NAK);
            }
            else
            {
                USBD_EP_TX_STAT_SET(1, EPTX_STALL);
            }
            send_packet(0, 0, 0);
            return;
        }
        break;
    case 0x810A: /* GET_INTERFACE */
        size = configuration;
        break;
    case 0x010B: /* SET_INTERFACE */
        if (configuration && !index && !value && !length)
        {
            configure_endpoint(1);
            send_packet(0, 0, 0);
            return;
        }
        break;
    case 0xA101: /* GET_REPORT for the numbered input report */
        if (configuration && !index && value == (0x0100U | HID_ACK_ID) && length)
        {
            response[0] = HID_ACK_ID;
            const uint8_t *report = BTABLE_COUNT(1) ? hid_ack : response;
            state = STATUS_OUT;
            send_packet(0, report, length < HID_INPUT_SIZE ? length : HID_INPUT_SIZE);
            return;
        }
        break;
    case 0x2109: /* SET_REPORT, command or data */
        if (configuration && !upload_finished && !index && length == HID_OUTPUT_SIZE &&
            (value == (0x0200U | HID_COMMAND_ID) || value == (0x0200U | HID_DATA_ID)))
        {
            pending_value = (uint8_t)value;
            state = REPORT_OUT;
            return;
        }
        hid_reset();
        break;
    case 0x210A: /* SET_IDLE */
        if (configuration && !index && !length &&
            ((uint8_t)value == 0 || (uint8_t)value == HID_ACK_ID))
        {
            idle_rate = value >> 8;
            send_packet(0, 0, 0);
            return;
        }
        break;
    case 0xA102: /* GET_IDLE */
        if (configuration && !index && value == HID_ACK_ID && length == 1)
        {
            response[0] = idle_rate;
            state = STATUS_OUT;
            send_packet(0, response, 1);
            return;
        }
        break;
    }

    if (size && length == size && !value && !index)
    {
        state = STATUS_OUT;
        send_packet(0, response, size);
        return;
    }
    stall_control();
}

static void handle_report(const uint8_t *data, uint16_t length)
{
    if (length != HID_OUTPUT_SIZE || data[0] != pending_value)
    {
        hid_reset();
        stall_control();
        return;
    }
    /* There are two replies here. The empty packet on endpoint 0 completes the USB
     * request. When the updater also needs a progress or finish message,
     * control_sent() sends that separately on endpoint 1. */
    switch (hid_output_report(data, length))
    {
    case HID_ACK:
        state = SEND_ACK;
        break;
    case HID_REBOOT:
        state = SEND_FINISH_ACK;
        break;
    case HID_ACCEPT:
        state = IDLE;
        break;
    default:
        stall_control();
        return;
    }
    send_packet(0, 0, 0);
}

static void control_sent(void)
{
    /* An IN data packet still needs its zero-length OUT status stage. */
    switch (state)
    {
    case STATUS_OUT:
        return;
    case SET_ADDRESS:
        /* The host still expects the status packet at the old address. Switch to
         * the assigned address only now that it has received that packet. */
        USBD_DADDR = DADDR_USBEN | pending_value;
        break;
    case SET_CONFIGURATION:
        /* Report enumeration only after the host ACKs the status packet. */
        configure_endpoint(pending_value);
        break;
    case SEND_ACK:
    case SEND_FINISH_ACK:
        /* A new session can replace a queued ACK from a disconnected tool.
         * Do not associate an older TX completion with the new report. */
        USBD_EP_TX_STAT_SET(1, EPTX_NAK);
        if (USBD_EPxCS(1) & EPxCS_TX_ST)
        {
            USBD_EP_TX_ST_CLEAR(1);
        }
        /* state goes back to IDLE below. Carry the reset decision over
         * to the separate endpoint 1 interrupt, which sets upload_finished
         * only after the PC has accepted the last acknowledgement. */
        reboot_after_ack = state == SEND_FINISH_ACK;
        send_packet(1, hid_ack, HID_INPUT_SIZE);
        break;
    default:
        break;
    }
    state = IDLE;
}

// -----------------------------------------------------------------------------
// Endpoint and packet RAM helpers
// -----------------------------------------------------------------------------

static void configure_endpoint(uint8_t value)
{
    configuration = value;
    reboot_after_ack = 0;
    hid_reset();
    BTABLE_TX(1) = EP1_TX_ADDR;
    BTABLE_COUNT(1) = 0;
    USBD_EPxCS(1) = (USBD_EPxCS(1) & (EPxCS_TX_DTG | EPxCS_TX_STA)) | EP_INTERRUPT | 1U;
    if (value)
    {
        USBD_EP_TX_STAT_SET(1, EPTX_NAK);
    }
}

static void send_packet(unsigned ep, const uint8_t *data, unsigned length)
{
    unsigned base = ep ? EP1_TX_ADDR : EP0_TX_ADDR;
    for (unsigned i = 0; i < length; i += 2)
    {
        uint16_t word = data[i];
        if (i + 1U < length)
        {
            word |= (uint16_t)data[i + 1U] << 8;
        }
        PMA(base + i) = word;
    }
    BTABLE_COUNT(ep) = length;
    USBD_EP_TX_STAT_SET(ep, EPTX_VALID);
}

static void receive_packet(uint8_t *data, unsigned length)
{
    for (unsigned i = 0; i < length; i += 2)
    {
        uint16_t word = (uint16_t)PMA(EP0_RX_ADDR + i);
        data[i] = (uint8_t)word;
        if (i + 1U < length)
        {
            data[i + 1U] = word >> 8;
        }
    }
}

static void disconnect_bus(void)
{
    /* No separate pull-up control pin has been identified on the WM150.
     * Briefly sink D+ open-drain while the peripheral is disabled. */
    gpio_bit_reset(GPIOA, GPIO_PIN_12);
    gpio_init(GPIOA, GPIO_MODE_OUT_OD, GPIO_OSPEED_2MHZ, GPIO_PIN_12);
    boot_delay_ms(USB_DISCONNECT_MS);
}

static void stall_control(void)
{
    state = IDLE;
    USBD_EP_TX_STAT_SET(0, EPTX_STALL);
    USBD_EP_RX_STAT_SET(0, EPRX_STALL);
}

static uint16_t le16(const uint8_t *p)
{
    return p[0] | ((uint16_t)p[1] << 8);
}
