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
 * The PC updater exchanges small messages called HID reports with the bootloader. This file
 * interprets those messages, tracks which page of the new application is expected next and
 * passes the data to flash.c. The replies tell the updater whether it can continue or needs to
 * handle a problem.
 */

#include "hid.h"

#include "beep.h"
#include "config.h"
#include "flash.h"
#include "usb.h"

#include <string.h>

// -----------------------------------------------------------------------------
// Protocol and descriptors
// -----------------------------------------------------------------------------

#define CMD_START      1U
#define CMD_FINISH     2U
#define ACK_PAGE       3U
#define COMMAND_PAGE   0xFFU
#define REPORT_PREFIX  8U
#define CHUNK_SIZE     (HID_OUTPUT_SIZE - REPORT_PREFIX)

_Static_assert((APP_END - APP_BASE) / PAGE_SIZE <= COMMAND_PAGE, "Page index too large");
_Static_assert(HID_OUTPUT_SIZE == USB_EP0_SIZE, "Expected a single control OUT packet");

static const uint8_t device_descriptor[] = {
    18, 1, 0x10, 0x01, 0, 0, 0, USB_EP0_SIZE,
    0x09, 0x12, 0xBA, 0xBE,  /* Existing HID VID/PID 1209:BEBA */
    0x00, HID_VERSION, 1, 2, 0, 1
};

static const uint8_t report_descriptor[] = {
    0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01,   /* Vendor application */
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 8,      /* Unsigned bytes */
    0x85, HID_COMMAND_ID, 0x09, 0x02, 0x95, HID_OUTPUT_SIZE - 1, 0x91, 0x02,
    0x85, HID_DATA_ID,    0x09, 0x03, 0x95, HID_OUTPUT_SIZE - 1, 0x91, 0x02,
    0x85, HID_ACK_ID,     0x09, 0x04, 0x95, HID_INPUT_SIZE - 1,  0x81, 0x02,
    0xC0
};

static const uint8_t configuration_descriptor[] = {
    9, 2, 34, 0, 1, 1, 0, 0xC0, 50,
    9, 4, 0, 0, 1, 3, 0, 0, 0,
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof(report_descriptor), 0,
    7, 5, 0x81, 3, HID_INPUT_SIZE, 0, 5
};

static const uint8_t language[] = {4, 3, 0x09, 0x04};
static const uint8_t vendor[] = {
    34, 3, 'w',0,'w',0,'w',0,'.',0,'s',0,'e',0,'r',0,'a',0,
    's',0,'i',0,'d',0,'i',0,'s',0,'.',0,'g',0,'r',0
};
static const uint8_t product[] = {
    48, 3, 'W',0,'M',0,'1',0,'5',0,'0',0,' ',0,'H',0,'I',0,'D',0,' ',0,
    'B',0,'o',0,'o',0,'t',0,'l',0,'o',0,'a',0,'d',0,'e',0,'r',0,' ',0,'v',0,'4',0
};

uint8_t hid_ack[HID_INPUT_SIZE];
static uint8_t page[PAGE_SIZE];
static uint8_t header[IMAGE_HEADER_SIZE];
static uint32_t session;
static uint32_t image_length;
static uint32_t received;

static hid_result_t handle_command(const uint8_t *report);
static hid_result_t handle_chunk(const uint8_t *report);
static hid_result_t acknowledge(uint8_t event, uint8_t index, const uint8_t *report);
static uint32_t read_le32(const uint8_t *p);

// -----------------------------------------------------------------------------
// HID output reports
// -----------------------------------------------------------------------------

hid_result_t hid_output_report(const uint8_t *data, uint16_t length)
{
    hid_result_t result = HID_REJECT;
    if (length == HID_OUTPUT_SIZE)
    {
        if (data[0] == HID_COMMAND_ID)
        {
            result = handle_command(data);
        }
        else if (data[0] == HID_DATA_ID)
        {
            result = handle_chunk(data);
        }
    }
    if (result == HID_REJECT || result == HID_REBOOT)
    {
        hid_reset();
    }
    return result;
}

void hid_reset(void)
{
    session = 0;
    received = 0;
    image_length = 0;
    flash_abort();
}

static hid_result_t handle_command(const uint8_t *report)
{
    uint32_t token = read_le32(report + 4);
    const uint8_t *metadata = report + REPORT_PREFIX;
    if (report[2] != HID_VERSION || report[3] != 0 || !token)
    {
        return HID_REJECT;
    }
    for (unsigned i = REPORT_PREFIX + IMAGE_HEADER_SIZE; i < HID_OUTPUT_SIZE; ++i)
    {
        if (report[i] != 0)
        {
            return HID_REJECT;
        }
    }

    if (report[1] == CMD_START)
    {
        /* A new START replaces a partial page even if USB never disconnected. */
        hid_reset();
        uint32_t length = read_le32(metadata + 8);
        if (!flash_header_valid(metadata) || !flash_begin(length, read_le32(metadata + 12)))
        {
            return HID_REJECT;
        }
        session = token;
        image_length = length;
        memcpy(header, metadata, sizeof(header));
        beep_request();
        return acknowledge(CMD_START, COMMAND_PAGE, report);
    }
    /* The finish request must refer to the same upload and repeat its original
     * image header. Only then can flash_finish() verify the stored bytes and make
     * the image bootable. */
    if (report[1] == CMD_FINISH && token == session && received == image_length &&
        !memcmp(header, metadata, sizeof(header)) && flash_finish())
    {
        beep_request();
        return acknowledge(CMD_FINISH, COMMAND_PAGE, report);
    }
    return HID_REJECT;
}

static hid_result_t handle_chunk(const uint8_t *report)
{
    /* received counts image bytes accepted so far, excluding USB headers
     * and padding. Use it to predict the next page and chunk before we
     * copy anything. For example, after 1,024 bytes the next report must
     * be chunk zero of page one, even if the last chunk was short. */
    unsigned index = received / PAGE_SIZE;
    unsigned offset = received % PAGE_SIZE;
    if (!session || read_le32(report + 4) != session || received >= image_length ||
        report[1] != index || report[2] != offset / CHUNK_SIZE)
    {
        return HID_REJECT;
    }

    /* A 64-byte report leaves 56 bytes after the header. Eighteen full
     * chunks fill 1,008 bytes of a 1,024-byte page. Only 16 bytes fit in
     * the last chunk, possibly fewer if the image ends first. */
    unsigned count = image_length - received;
    if (count > PAGE_SIZE - offset)
    {
        count = PAGE_SIZE - offset;
    }
    if (count > CHUNK_SIZE)
    {
        count = CHUNK_SIZE;
    }
    if (report[3] != count)
    {
        return HID_REJECT;
    }
    for (unsigned i = REPORT_PREFIX + count; i < HID_OUTPUT_SIZE; ++i)
    {
        if (report[i] != 0xFFU)
        {
            return HID_REJECT;
        }
    }
    memcpy(page + offset, report + REPORT_PREFIX, count);
    received += count;
    offset += count;
    /* One USB report carries only part of a flash page. Accept each piece into
     * RAM, but acknowledge a page to the updater only after it has been written.
     * The last page can end partway through. */
    if (offset < PAGE_SIZE && received < image_length)
    {
        return HID_ACCEPT;
    }
    memset(page + offset, 0xFF, PAGE_SIZE - offset);
    if (!flash_write_page(APP_BASE + index * PAGE_SIZE, page))
    {
        return HID_REJECT;
    }
    return acknowledge(ACK_PAGE, index, report);
}

static hid_result_t acknowledge(uint8_t event, uint8_t index, const uint8_t *report)
{
    hid_ack[0] = HID_ACK_ID;
    hid_ack[1] = event;
    hid_ack[2] = index;
    hid_ack[3] = HID_VERSION;
    memcpy(hid_ack + 4, report + 4, 4);
    return event == CMD_FINISH ? HID_REBOOT : HID_ACK;
}

// -----------------------------------------------------------------------------
// Enumeration and command helpers
// -----------------------------------------------------------------------------

uint16_t hid_descriptor(uint16_t value, const uint8_t **data)
{
    switch (value)
    {
    case 0x0100:
        *data = device_descriptor;
        return sizeof(device_descriptor);
    case 0x0200:
        *data = configuration_descriptor;
        return sizeof(configuration_descriptor);
    case 0x0300:
        *data = language;
        return sizeof(language);
    case 0x0301:
        *data = vendor;
        return sizeof(vendor);
    case 0x0302:
        *data = product;
        return sizeof(product);
    case 0x2100:
        *data = configuration_descriptor + 18;
        return 9;
    case 0x2200:
        *data = report_descriptor;
        return sizeof(report_descriptor);
    default:
        return 0;
    }
}

static uint32_t read_le32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
