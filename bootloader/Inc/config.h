#ifndef WM150_BOOT_CONFIG_H
#define WM150_BOOT_CONFIG_H

/* GD32F103CBT6. Only application erase pages 36 through 125 are writable. */
#define APP_BASE          0x08009000UL
#define APP_END           0x0801F800UL
#define PAGE_SIZE         1024U
#define RAM_BASE          0x20000000UL
#define RAM_END           0x20005000UL

/* Time allowed for the host to finish configuring a USB-powered unit. */
#define USB_ENUMERATION_MS 10000U
#define USB_DISCONNECT_MS 20U

#endif
