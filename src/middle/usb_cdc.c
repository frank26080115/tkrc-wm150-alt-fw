/*
 * This driver makes the meter appear as a serial port on the PC using the USB Communications
 * Device Class (CDC). It handles USB connection changes and moves packets between the computer
 * and the application. A command can span several packets, and a packet can contain several
 * commands. The console code assembles those bytes into lines.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "usbd_conf.h"

#include "middle/usb_cdc.h"
#include "sys_utils.h"

#include "cdc_acm_core.h"
#include "usbd_lld_int.h"
#include "usbd_lld_regs.h"

#include <string.h>

// -----------------------------------------------------------------------------
// Globals
// -----------------------------------------------------------------------------

static usb_dev       device;
static usb_class     serial_class;
static volatile bool new_session, closed;
static bool          dtr;

_Static_assert(USB_CDC_PACKET_SIZE == USB_CDC_RX_LEN, "CDC receive buffer size");
_Static_assert(sizeof(usb_cdc_desc_config_set) == USB_CDC_ACM_CONFIG_DESC_SIZE, "CDC configuration descriptor packing");

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static uint8_t configure(usb_dev* dev, uint8_t index);
static uint8_t control_request(usb_dev* dev, usb_req* req);
static void    discard_transfers(usb_dev* dev);

// -----------------------------------------------------------------------------
// USB startup and interrupt handling
// -----------------------------------------------------------------------------

void usb_cdc_init(void)
{
    new_session = dtr = closed = false;
    /* The bootloader enumerates as HID. Force a fresh attach for CDC even
     * when the cable stays connected through the jump to the application. */
    gpio_bit_reset(GPIOA, GPIO_PIN_12);
    gpio_init(GPIOA, GPIO_MODE_OUT_OD, GPIO_OSPEED_2MHZ, GPIO_PIN_12);
    delay_ms(20);

    /* SystemInit already selected PLL / 1.5 for the 48 MHz USB clock. */
    rcu_periph_clock_enable(RCU_USBD);
    rcu_periph_reset_enable(RCU_USBDRST);
    rcu_periph_reset_disable(RCU_USBDRST);
    USBD_CTL = CTL_SETRST;
    delay_ms(1);

    /* Keep the SDK descriptors and bulk callbacks. Its echo example treats
     * SET_LINE_CODING as received serial data, so omit that completion hook. */
    serial_class             = cdc_class;
    serial_class.init        = configure;
    serial_class.req_process = control_request;
    serial_class.ctlx_out    = NULL;
    usbd_init(&device, &cdc_desc, &serial_class);
    usbd_connect(&device);

    /* No SOF callbacks or remote wakeup. SysTick and ADC DMA take priority. */
    USBD_CTL &= ~(CTL_SOFIE | CTL_ESOFIE);
    NVIC_SetPriority(USBD_LP_CAN0_RX0_IRQn, 2U);
    NVIC_ClearPendingIRQ(USBD_LP_CAN0_RX0_IRQn);
    NVIC_EnableIRQ(USBD_LP_CAN0_RX0_IRQn);
    gpio_init(GPIOA, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ, GPIO_PIN_11 | GPIO_PIN_12);
}

void USBD_LP_CAN0_RX0_IRQHandler(void)
{
    bool was_online = device.cur_status == USBD_CONFIGURED;
    usbd_isr();
    if (was_online != (device.cur_status == USBD_CONFIGURED))
    {
        /* Reset bypasses the class deinit callback. Signal a session loss
         * now, even if the host never sets another configuration. */
        if (device.cur_status == USBD_SUSPENDED)
        {
            discard_transfers(&device);
        }
        new_session = true;
    }
}

// -----------------------------------------------------------------------------
// Foreground packet transfers
// -----------------------------------------------------------------------------

/* This consumes a change notification exactly once. Closing a terminal counts too.
 * The caller must discard the old session first, then use usb_cdc_online() to
 * decide whether a replacement console can start. */
bool usb_cdc_new_session(void)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    usb_cdc_handler* cdc = device.class_data[CDC_COM_INTERFACE];
    if (closed && device.cur_status == USBD_CONFIGURED && cdc->packet_receive)
    {
        /* A new terminal may omit DTR even if its predecessor used it. */
        closed      = false;
        new_session = true;
    }
    bool changed = new_session;
    new_session  = false;
    __set_PRIMASK(mask);
    return changed;
}

/* Check without clearing the flag. Code in the middle of a command can stop here
 * and leave cleanup to the next pass through the console. */
bool usb_cdc_session_changed(void)
{
    return new_session;
}

bool usb_cdc_online(void)
{
    /* A configured port can still have a change waiting to be handled. Block
     * traffic until the previous terminal's input and replies have been cleared. */
    return device.cur_status == USBD_CONFIGURED && !closed && !new_session;
}

bool usb_cdc_tx_ready(void)
{
    usb_cdc_handler* cdc = device.class_data[CDC_COM_INTERFACE];
    return usb_cdc_online() && cdc && cdc->packet_sent;
}

void usb_cdc_discard_input(void)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    usb_cdc_handler* cdc = device.class_data[CDC_COM_INTERFACE];
    if (usb_cdc_online() && cdc->packet_receive)
    {
        cdc_acm_data_receive(&device);
    }
    __set_PRIMASK(mask);
}

size_t usb_cdc_read(uint8_t packet[USB_CDC_PACKET_SIZE])
{
    /* Hold off reconfiguration while consuming and rearming one OUT packet. */
    size_t   length = 0;
    uint32_t mask   = __get_PRIMASK();
    __disable_irq();
    usb_cdc_handler* cdc = device.class_data[CDC_COM_INTERFACE];
    if (usb_cdc_online() && cdc->packet_receive)
    {
        length = cdc->receive_length;
        memcpy(packet, cdc->data, length);
        cdc_acm_data_receive(&device);
    }
    __set_PRIMASK(mask);
    return length;
}

size_t usb_cdc_write(const uint8_t* data, size_t length)
{
    /* usbd_ep_send copies one packet into dedicated USB RAM synchronously.
     * Only the IN completion interrupt can make this endpoint writable again. */
    size_t   sent = 0;
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    usb_cdc_handler* cdc = device.class_data[CDC_COM_INTERFACE];
    if (usb_cdc_tx_ready() && length)
    {
        sent             = USB_MIN(length, USB_CDC_PACKET_SIZE);
        cdc->packet_sent = 0;
        usbd_ep_send(&device, CDC_IN_EP, (uint8_t*)data, (uint16_t)sent);
    }
    __set_PRIMASK(mask);
    return sent;
}

// -----------------------------------------------------------------------------
// CDC class callbacks (USB interrupt context)
// -----------------------------------------------------------------------------

static uint8_t configure(usb_dev* dev, uint8_t index)
{
    uint8_t status = cdc_class.init(dev, index);
    if (status == USBD_OK)
    {
        dtr = closed = false;
        new_session  = true;
        cdc_acm_data_receive(dev);
    }
    return status;
}

static uint8_t control_request(usb_dev* dev, usb_req* req)
{
    if (req->wIndex != CDC_COM_INTERFACE || dev->cur_status != USBD_CONFIGURED)
    {
        return REQ_NOTSUPP;
    }
    if (req->bmRequestType == 0x21U && req->bRequest == SET_CONTROL_LINE_STATE && req->wLength == 0U)
    {
        /* Forget partial commands on close. Also support clients that never
         * assert DTR, so receiving commands does not depend on this signal. */
        bool open = (req->wValue & 1U) != 0;
        if (dtr && !open)
        {
            discard_transfers(dev);
            closed      = true;
            new_session = true;
        }
        if (open && closed)
        {
            closed      = false;
            new_session = true;
        }
        dtr = open;
        return REQ_SUPP;
    }
    if (req->wLength == sizeof(acm_line) && ((req->bmRequestType == 0x21U && req->bRequest == SET_LINE_CODING) ||
                                             (req->bmRequestType == 0xA1U && req->bRequest == GET_LINE_CODING)))
    {
        return cdc_class.req_process(dev, req);
    }
    return REQ_NOTSUPP;
}

static void discard_transfers(usb_dev* dev)
{
    /* Withdraw stalled IN data from packet RAM without changing the USB
     * data toggle. No previous reply may leak into the next session. */
    unsigned ep = EP_ID(CDC_IN_EP);
    USBD_EP_TX_STAT_SET(ep, EPTX_NAK);
    if (USBD_EPxCS(ep) & EPxCS_TX_ST)
    {
        USBD_EP_TX_ST_CLEAR(ep);
    }
    usb_cdc_handler* cdc = dev->class_data[CDC_COM_INTERFACE];
    cdc->packet_sent     = 1;
    if (cdc->packet_receive)
    {
        cdc_acm_data_receive(dev);
    }
}
