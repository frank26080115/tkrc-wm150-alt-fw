/* Exercise the application console through USBD packet RAM and its real IRQ. */

#include "cli.h"
#include "sys_utils.h"
#include "version.h"

#include "cdc_acm_core.h"
#include "usbd_lld_core.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

uint32_t usb_registers[32], packet_ram[256], uid[3] = {1, 2, 3};
static unsigned resets;
static char reply[1024];

void USBD_LP_CAN0_RX0_IRQHandler(void);
static void enumerate(void);
static void test_commands(void);
static void setup(uint8_t type, uint8_t request, uint16_t value, uint16_t length);
static void host_out(unsigned ep, const void *data, size_t length, bool is_setup);
static size_t host_in(unsigned ep, void *buffer);
static void exchange(const char *text);

// -----------------------------------------------------------------------------
// USB enumeration and serial console
// -----------------------------------------------------------------------------

int main(void)
{
    cli_init();
    cli_process();
    enumerate();
    test_commands();
    assert(resets == 1);
    puts("WM150 USB CDC enumeration and CLI tests passed");
    return 0;
}

static void enumerate(void)
{
    uint8_t data[80];
    USBD_INTF = INTF_RSTIF;
    USBD_LP_CAN0_RX0_IRQHandler();
    assert(USBD_DADDR == DADDR_USBEN);

    setup(0x80, USB_GET_DESCRIPTOR, USB_DESCTYPE_DEV << 8, 64);
    assert(host_in(0, data) == 18 && data[4] == USB_CLASS_CDC);
    assert(data[5] == USB_CDC_SUBCLASS_ACM);
    host_out(0, NULL, 0, false);
    setup(0, USB_SET_ADDRESS, 5, 0);
    assert(host_in(0, data) == 0 && USBD_DADDR == (DADDR_USBEN | 5));

    setup(0x80, USB_GET_DESCRIPTOR, USB_DESCTYPE_CONFIG << 8, sizeof(data));
    assert(host_in(0, data) == 64);
    assert(host_in(0, data + 64) == 3);
    assert(data[2] == 67 && data[4] == 2 && data[14] == USB_CLASS_CDC);
    host_out(0, NULL, 0, false);
    setup(0, USB_SET_CONFIGURATION, 1, 0);
    assert(host_in(0, data) == 0);

    const uint8_t coding[] = {0x80, 0x25, 0, 0, 0, 0, 8};
    setup(0x21, SET_LINE_CODING, 0, sizeof(coding));
    host_out(0, coding, sizeof(coding), false);
    assert(host_in(0, data) == 0);
    setup(0xA1, GET_LINE_CODING, 0, sizeof(coding));
    assert(host_in(0, data) == sizeof(coding));
    assert(memcmp(coding, data, sizeof(coding)) == 0);
    host_out(0, NULL, 0, false);
    setup(0x21, SET_CONTROL_LINE_STATE, 1, 0);
    assert(host_in(0, data) == 0);
    exchange("");
    assert(strcmp(reply, "> ") == 0);
}

static void test_commands(void)
{
    char expected[128];
    exchange("ver");
    exchange("sion\r\nversion\n");
    snprintf(expected, sizeof(expected), "sion\r\n%s\r\n> version\r\n%s\r\n> ",
             firmware_version, firmware_version);
    assert(strcmp(reply, expected) == 0);

    exchange("help\r");
    assert(strstr(reply, "version") && strstr(reply, "reboot") && strstr(reply, "\r\n> "));
    exchange("r\rreboot extra\rreboot --help\r");
    assert(resets == 0);

    /* A port close must not leave half a reboot command for the next open. */
    exchange("reb");
    host_out(CDC_OUT_EP, "reboot\r", 7, false);
    setup(0x21, SET_CONTROL_LINE_STATE, 0, 0);
    assert(host_in(0, reply) == 0);
    setup(0x21, SET_CONTROL_LINE_STATE, 1, 0);
    assert(host_in(0, reply) == 0);
    exchange("oot\r");
    assert(resets == 0);

    /* Stop polling IN while another command arrives. The first reply must
     * survive, and the application must keep returning to the caller. */
    host_out(CDC_OUT_EP, "version\r", 8, false);
    cli_process();
    host_out(CDC_OUT_EP, "version\r", 8, false);
    for (unsigned i = 0; i < 10; ++i)
    {
        cli_process();
    }
    exchange("");
    snprintf(expected, sizeof(expected), "version\r\n%s\r\n> version\r\n%s\r\n> ",
             firmware_version, firmware_version);
    assert(strcmp(reply, expected) == 0);
    exchange("reboot\r\n");
    assert(resets == 1);
}

// -----------------------------------------------------------------------------
// Host transactions and board substitutes
// -----------------------------------------------------------------------------

static void exchange(const char *text)
{
    if (*text)
    {
        host_out(CDC_OUT_EP, text, strlen(text), false);
    }
    size_t length = 0;
    for (unsigned i = 0; i < 32; ++i)
    {
        cli_process();
        if ((USBD_EPxCS(EP_ID(CDC_IN_EP)) & EPxCS_TX_STA) == EPTX_VALID)
        {
            assert(length + USB_CDC_PACKET_SIZE < sizeof(reply));
            length += host_in(EP_ID(CDC_IN_EP), reply + length);
        }
    }
    reply[length] = 0;
}

static void setup(uint8_t type, uint8_t request, uint16_t value, uint16_t length)
{
    usb_req packet = {type, request, value, 0, length};
    host_out(0, &packet, sizeof(packet), true);
}

static void host_out(unsigned ep, const void *data, size_t length, bool is_setup)
{
    const uint8_t *bytes = data;
    assert(length <= 64 && (is_setup || (USBD_EPxCS(ep) & EPxCS_RX_STA) == EPRX_VALID));
    for (size_t i = 0; i < length; i += 2)
    {
        packet_ram[(btable_ep[ep].rx_addr + i) / 2] =
            bytes[i] | ((i + 1 < length ? bytes[i + 1] : 0xAAU) << 8);
    }
    btable_ep[ep].rx_count = (btable_ep[ep].rx_count & ~EPRCNT_CNT) | (uint32_t)length;
    USBD_EP_RX_STAT_SET(ep, EPRX_NAK);
    USBD_EPxCS(ep) &= ~EPxCS_SETUP;
    USBD_EPxCS(ep) |= EPxCS_RX_ST | (is_setup ? EPxCS_SETUP : 0U);
    USBD_INTF = INTF_STIF | INTF_DIR | ep;
    USBD_LP_CAN0_RX0_IRQHandler();
}

static size_t host_in(unsigned ep, void *buffer)
{
    uint8_t *bytes = buffer;
    size_t count = btable_ep[ep].tx_count;
    assert(count <= 64 && (USBD_EPxCS(ep) & EPxCS_TX_STA) == EPTX_VALID);
    for (size_t i = 0; i < count; ++i)
    {
        bytes[i] = (uint8_t)(packet_ram[(btable_ep[ep].tx_addr + i) / 2] >> (8 * (i & 1)));
    }
    USBD_EP_TX_STAT_SET(ep, EPTX_NAK);
    USBD_EPxCS(ep) |= EPxCS_TX_ST;
    USBD_INTF = INTF_STIF | ep;
    USBD_LP_CAN0_RX0_IRQHandler();
    return count;
}

void delay_ms(uint32_t milliseconds)
{
    (void)milliseconds;
}

void system_reset(void)
{
    ++resets;
}
