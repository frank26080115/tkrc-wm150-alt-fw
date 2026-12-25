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

#ifndef WM150_BOOT_HID_H
#define WM150_BOOT_HID_H

/* HID bootloader protocol. All state belongs to the USB interrupt handler. */
#include <stdint.h>

/* Both sizes include the numbered report's first byte. */
#define HID_VERSION      4U
#define HID_COMMAND_ID   1U
#define HID_DATA_ID      2U
#define HID_ACK_ID       3U
#define HID_OUTPUT_SIZE 64U
#define HID_INPUT_SIZE   8U

typedef enum
{
    HID_REJECT,
    HID_ACCEPT,
    HID_ACK,
    HID_REBOOT
} hid_result_t;

extern uint8_t hid_ack[HID_INPUT_SIZE];

void hid_reset(void);
hid_result_t hid_output_report(const uint8_t *data, uint16_t length);
uint16_t hid_descriptor(uint16_t value, const uint8_t **data);

#endif
