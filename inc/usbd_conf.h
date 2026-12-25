#ifndef WM150_USBD_CONF_H
#define WM150_USBD_CONF_H

/* GigaDevice USBD device stack for the GD32F103, with one CDC ACM function. */
#include "gd32f10x.h"
#include "middle/usb_cdc.h"

#define USBD_CFG_MAX_NUM          1U
#define USBD_ITF_MAX_NUM          2U
#define EP_COUNT                  4U
#define CDC_COM_INTERFACE         0U
#define CDC_IN_EP                 EP_IN(1U)
#define CDC_OUT_EP                EP_OUT(2U)
#define CDC_CMD_EP                EP_IN(3U)
#define CDC_ACM_DATA_PACKET_SIZE  USB_CDC_PACKET_SIZE
#define CDC_ACM_CMD_PACKET_SIZE   16U

/* Byte offsets into the 512-byte USB packet RAM. Reserve the first 64
 * bytes for the endpoint table. All endpoints are single buffered. */
#define BTABLE_OFFSET             0x000U
#define EP0_TX_ADDR               0x040U
#define EP0_RX_ADDR               0x080U
#define BULK_TX_ADDR              0x0C0U
#define BULK_RX_ADDR              0x100U
#define INT_TX_ADDR               0x140U

/* The WM150 uses a fixed D+ pull-up. The library's optional GPIO callback
 * has an empty pin mask. usb_cdc_init handles detach on PA12 directly. */
#define USB_PULLUP                GPIOA
#define USB_PULLUP_PIN            0U

#endif /* WM150_USBD_CONF_H */
