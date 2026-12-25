#ifndef WM150_MIDDLE_USB_CDC_H
#define WM150_MIDDLE_USB_CDC_H

/* Nonblocking USB serial I/O. Read into a full packet buffer. Writes return
 * the number of bytes accepted, including zero while the host is busy. */
#include "wm_common.h"

#define USB_CDC_PACKET_SIZE 64U

void usb_cdc_init(void);
bool usb_cdc_new_session(void);
size_t usb_cdc_read(uint8_t packet[USB_CDC_PACKET_SIZE]);
size_t usb_cdc_write(const uint8_t *data, size_t length);

#endif /* WM150_MIDDLE_USB_CDC_H */
