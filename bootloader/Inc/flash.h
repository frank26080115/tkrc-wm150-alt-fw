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
* Split from hid.c by Michel Stempin <michel.stempin@wanadoo.fr>
*/

#ifndef WM150_BOOT_FLASH_H
#define WM150_BOOT_FLASH_H

#include <stdint.h>

/* WMF1, W150, exact length and CRC32. The two integers are little endian. */
#define IMAGE_HEADER_SIZE 16U
int flash_header_valid(const uint8_t *header);

/* Boot only an image with a WMF1 header, valid vectors and matching CRC32. */
int flash_app_valid(void);
/* For validated applications only. Legacy firmware drives PA8 immediately. */
int flash_app_checks_pa8(void);

/* START replaces any pending transfer without touching flash. Supply full
 * pages in order from APP_BASE, padding beyond the exact length with 0xFF.
 * FINISH verifies the stored image before committing the first two vectors.
 * The integer functions return 1 on success. */
int flash_begin(uint32_t length, uint32_t crc);
void flash_abort(void);
int flash_write_page(uint32_t address, const uint8_t *page);
int flash_finish(void);

#endif /* WM150_BOOT_FLASH_H */
