#ifndef WM150_MIDDLE_USB_CDC_H
#define WM150_MIDDLE_USB_CDC_H

/* Nonblocking USB serial I/O. Read into a full packet buffer. Writes return
 * the number of bytes accepted, including zero while the host is busy. */
#include "wm_common.h"

#define USB_CDC_PACKET_SIZE 64U

void usb_cdc_init(void);
/* In either foreground loop consume a session change before any I/O.
 * A reset/close can arrive without a subsequent open. Invalidate old
 * buffers even when offline. Do not call the command parser in fast mode. */
bool   usb_cdc_new_session(void);
bool   usb_cdc_session_changed(void);
bool   usb_cdc_online(void);
bool   usb_cdc_tx_ready(void);
void   usb_cdc_discard_input(void);
size_t usb_cdc_read(uint8_t packet[USB_CDC_PACKET_SIZE]);
size_t usb_cdc_write(const uint8_t* data, size_t length);

#endif /* WM150_MIDDLE_USB_CDC_H */
