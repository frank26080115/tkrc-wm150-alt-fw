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
 */

#ifndef WM150_BOOT_USB_H
#define WM150_BOOT_USB_H

/* GD32F103 USBD. One control packet holds an entire output report. */
#define USB_EP0_SIZE 64U

void USB_Init(void);
void USB_Shutdown(void);
int USB_Configured(void);
int USB_UploadFinished(void);
void USBD_LP_CAN0_RX0_IRQHandler(void);

#endif
