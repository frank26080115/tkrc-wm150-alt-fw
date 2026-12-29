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
* Split January 2019 from hid.c
*	by Michel Stempin <michel.stempin@wanadoo.fr>
*/

/*
 * A firmware update writes the application area of flash one page at a time. This file checks
 * where the data will go and verifies the completed image using a checksum called CRC32. The
 * bootloader also checks the image at startup so an interrupted upload can be detected before
 * the processor jumps into the application.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "flash.h"

#include "config.h"
#include "gd32f10x_crc.h"
#include "gd32f10x_fmc.h"

// -----------------------------------------------------------------------------
// Application image
// -----------------------------------------------------------------------------

#define VECTOR_BYTES   8U
#define HEADER_OFFSET  0x104U  /* After the 65 GD32F103CBT6 vectors. */
#define TARGET_OFFSET  (HEADER_OFFSET + 4U)
#define LENGTH_OFFSET  (HEADER_OFFSET + 8U)
#define CRC_OFFSET     (HEADER_OFFSET + 12U)
#define CODE_OFFSET    (HEADER_OFFSET + IMAGE_HEADER_SIZE)
#define IMAGE_MAGIC    0x31464D57U  /* "WMF1", little endian */
#define IMAGE_TARGET   0x30353157U  /* "W150", little endian */

_Static_assert(PAGE_SIZE == 1024U, "GD32F103CBT6 flash page size");
_Static_assert(CRC_OFFSET % 4U == 0 && CODE_OFFSET == CRC_OFFSET + 4U,
               "CRC field must be the last aligned word of the image header");
_Static_assert(CODE_OFFSET <= PAGE_SIZE, "Image header must fit in the first page");
_Static_assert(APP_BASE % PAGE_SIZE == 0 && APP_END % PAGE_SIZE == 0,
               "Application area must occupy complete pages");
_Static_assert(APP_BASE >= 0x08009000UL && APP_BASE < APP_END && APP_END <= 0x0801F800UL,
               "Application would overlap reserved flash");

typedef struct
{
    uint32_t length;
    uint32_t crc;
    uint32_t stack;
    uint32_t reset;
    uint32_t next_address;
} upload_t;

static upload_t upload;

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static int page_valid(uint32_t address, const uint8_t *page);
static int image_valid(uint32_t stack, uint32_t reset, uint32_t length, uint32_t crc);
static uint32_t image_crc32(uint32_t stack, uint32_t reset, uint32_t length);
static int length_valid(uint32_t length);
static int vectors_valid(uint32_t stack, uint32_t reset, uint32_t length);
static int begin_programming(void);
static int program_halfword(uint32_t address, uint16_t value);
static uint32_t read_word(const uint8_t *bytes);
static uint16_t read_halfword(const uint8_t *bytes);

// -----------------------------------------------------------------------------
// Upload and boot
// -----------------------------------------------------------------------------

int flash_begin(uint32_t length, uint32_t crc)
{
    flash_abort();
    if (!length_valid(length))
    {
        return 0;
    }
    upload.length = length;
    upload.crc = crc;
    upload.next_address = APP_BASE;
    return 1;
}

void flash_abort(void)
{
    upload = (upload_t){0};
}

int flash_write_page(uint32_t address, const uint8_t *page)
{
    if (!page_valid(address, page))
    {
        flash_abort();
        return 0;
    }

    /* Leave the first two words erased until flash_finish() verifies the whole
     * upload. They tell the processor where to put the stack and start executing.
     * Without them a partial upload cannot pass the boot check. */
    uint32_t offset = address == APP_BASE ? VECTOR_BYTES : 0U;
    int ok = begin_programming() && fmc_page_erase(address) == FMC_READY;
    if (ok && address == APP_BASE)
    {
        ok = REG32(APP_BASE) == UINT32_MAX && REG32(APP_BASE + 4U) == UINT32_MAX;
    }
    for (; ok && offset < PAGE_SIZE; offset += 2U)
    {
        ok = program_halfword(address + offset, read_halfword(page + offset));
    }
    fmc_bank0_lock();
    if (!ok)
    {
        flash_abort();
        return 0;
    }
    upload.next_address += PAGE_SIZE;
    return 1;
}

int flash_finish(void)
{
    upload_t completed = upload;
    flash_abort();
    /* Each accepted page starts before the declared end. Crossing that end
     * therefore requires all pages, including the final partial one. */
    if (completed.next_address < APP_BASE + completed.length ||
        REG32(APP_BASE) != UINT32_MAX || REG32(APP_BASE + 4U) != UINT32_MAX ||
        !image_valid(completed.stack, completed.reset, completed.length, completed.crc))
    {
        return 0;
    }

    /* Only the final halfword turns the erased MSP into a valid RAM address. */
    int ok = begin_programming() &&
             program_halfword(APP_BASE + 4U, (uint16_t)completed.reset) &&
             program_halfword(APP_BASE + 6U, (uint16_t)(completed.reset >> 16)) &&
             program_halfword(APP_BASE, (uint16_t)completed.stack) &&
             program_halfword(APP_BASE + 2U, (uint16_t)(completed.stack >> 16));
    fmc_bank0_lock();
    return ok && flash_app_valid();
}

int flash_app_valid(void)
{
    return image_valid(REG32(APP_BASE), REG32(APP_BASE + 4U),
                       REG32(APP_BASE + LENGTH_OFFSET), REG32(APP_BASE + CRC_OFFSET));
}

int flash_app_checks_pa8(void)
{
    /* "PA8?" immediately follows the HID header and is covered by the CRC. */
    return REG32(APP_BASE + LENGTH_OFFSET) >= CODE_OFFSET + 4U &&
           REG32(APP_BASE + CODE_OFFSET) == 0x3F384150U;
}

int flash_header_valid(const uint8_t *header)
{
    return header && read_word(header) == IMAGE_MAGIC &&
           read_word(header + 4U) == IMAGE_TARGET &&
           length_valid(read_word(header + 8U));
}

// -----------------------------------------------------------------------------
// Image validation
// -----------------------------------------------------------------------------

static int page_valid(uint32_t address, const uint8_t *page)
{
    if (!page || address != upload.next_address || address < APP_BASE ||
        address > APP_END - PAGE_SIZE || address % PAGE_SIZE != 0 ||
        address >= APP_BASE + upload.length)
    {
        return 0;
    }

    /* Reject a mismatched START or wrong target before the first erase. */
    if (address == APP_BASE)
    {
        upload.stack = read_word(page);
        upload.reset = read_word(page + 4U);
        if (!vectors_valid(upload.stack, upload.reset, upload.length) ||
            !flash_header_valid(page + HEADER_OFFSET) ||
            read_word(page + LENGTH_OFFSET) != upload.length ||
            read_word(page + CRC_OFFSET) != upload.crc)
        {
            return 0;
        }
    }

    /* Bit zero selects the ARM Thumb instruction set. Clear it to find the actual
     * address of the first instruction and check the page containing it. */
    uint32_t entry = upload.reset & ~1U;
    if (entry >= address && entry < address + PAGE_SIZE &&
        read_halfword(page + (entry - address)) == UINT16_MAX)
    {
        return 0;
    }

    /* Padding is excluded from CRC32, so allow only erased values there. */
    for (uint32_t i = APP_BASE + upload.length - address; i < PAGE_SIZE; ++i)
    {
        if (page[i] != UINT8_MAX)
        {
            return 0;
        }
    }
    return 1;
}

static int image_valid(uint32_t stack, uint32_t reset, uint32_t length, uint32_t crc)
{
    return length_valid(length) && vectors_valid(stack, reset, length) &&
           REG32(APP_BASE + HEADER_OFFSET) == IMAGE_MAGIC &&
           REG32(APP_BASE + TARGET_OFFSET) == IMAGE_TARGET &&
           REG32(APP_BASE + LENGTH_OFFSET) == length &&
           REG32(APP_BASE + CRC_OFFSET) == crc &&
           REG16(reset & ~1U) != UINT16_MAX &&
           image_crc32(stack, reset, length) == crc;
}

static uint32_t image_crc32(uint32_t stack, uint32_t reset, uint32_t length)
{
    /* GD32F10x manual section 8.2 specifies 4 AHB cycles per 32-bit word.
     * Allowing 10-16 cycles/word for the whole loop at 72 MHz gives an
     * estimated 1.2-1.9 ms for 33 KiB and 3.2-5.1 ms for the full 90 KiB.
     * One scan at boot, two at FINISH (before and after vector commit).
     * Excludes oscillator startup. Verify on the board with DWT_CYCCNT. */
    rcu_periph_clock_enable(RCU_CRC);
    crc_data_register_reset();

    /* The peripheral consumes bits MSB first. RBIT on a little-endian word
     * feeds bytes in address order, LSB first, as expected by zlib.crc32.
     * Stream directly into CRC_DATA to avoid a readback on every write. */
    /* During FINISH the first eight bytes of flash are still erased.
     * The caller supplies the two words saved from page zero in RAM.
     * At boot they come from flash. In both cases we check exactly the
     * same sequence of bytes as the PC used to calculate the checksum. */
    CRC_DATA = __RBIT(stack);
    CRC_DATA = __RBIT(reset);
    for (uint32_t offset = VECTOR_BYTES; offset < CRC_OFFSET; offset += 4U)
    {
        CRC_DATA = __RBIT(REG32(APP_BASE + offset));
    }
    CRC_DATA = 0U; /* The image's own CRC field counts as four zero bytes. */
    uint32_t aligned_length = length & ~3U;
    for (uint32_t address = APP_BASE + CODE_OFFSET; address < APP_BASE + aligned_length; address += 4U)
    {
        CRC_DATA = __RBIT(REG32(address));
    }
    uint32_t crc = __RBIT(crc_data_register_read());
    rcu_periph_clock_disable(RCU_CRC);

    /* The CRC port accepts whole words only. Finish at most three bytes
     * without including the erased padding after an unaligned image. */
    if (aligned_length != length)
    {
        uint32_t tail = REG32(APP_BASE + aligned_length);
        for (unsigned i = aligned_length; i < length; ++i)
        {
            crc ^= tail & 0xFFU;
            for (unsigned bit = 0; bit < 8U; ++bit)
            {
                crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320U : 0U);
            }
            tail >>= 8;
        }
    }
    return ~crc;
}

static int length_valid(uint32_t length)
{
    return length >= CODE_OFFSET + 2U && length <= APP_END - APP_BASE;
}

static int vectors_valid(uint32_t stack, uint32_t reset, uint32_t length)
{
    return stack > RAM_BASE && stack <= RAM_END && (stack & 7U) == 0 &&
           (reset & 1U) != 0 && reset >= APP_BASE + CODE_OFFSET && reset < APP_BASE + length;
}

// -----------------------------------------------------------------------------
// FMC and byte helpers
// -----------------------------------------------------------------------------

static int begin_programming(void)
{
    fmc_bank0_unlock();
    fmc_flag_clear(FMC_FLAG_BANK0_END);
    fmc_flag_clear(FMC_FLAG_BANK0_PGERR);
    fmc_flag_clear(FMC_FLAG_BANK0_WPERR);
    return (FMC_CTL0 & FMC_CTL0_LK) == 0;
}

static int program_halfword(uint32_t address, uint16_t value)
{
    if (value != UINT16_MAX && fmc_halfword_program(address, value) != FMC_READY)
    {
        return 0;
    }
    return REG16(address) == value;
}

static uint32_t read_word(const uint8_t *bytes)
{
    return read_halfword(bytes) | ((uint32_t)read_halfword(bytes + 2) << 16);
}

static uint16_t read_halfword(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8));
}
