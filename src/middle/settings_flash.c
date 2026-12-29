/*
 * Flash memory must be erased a page at a time before new settings can be written. This file
 * performs those hardware operations for the two pages reserved for the meter. It reports
 * whether each operation succeeded so settings_store.c can manage the two copies and decide
 * which one to use.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

/* The device header declares bool before <stdbool.h> defines the macro. */
#include "gd32f10x_fmc.h"
#include "middle/settings_flash.h"

#include <stddef.h>

// -----------------------------------------------------------------------------
// Geometry and function prototypes
// -----------------------------------------------------------------------------

#define FACTORY_PAGE    0x08003400UL
#define FACTORY_ID_BASE 0x1FFFF7ACUL

_Static_assert(WM_SETTINGS_MAIN_ADDRESS % WM_SETTINGS_PAGE_SIZE == 0, "Page alignment");
_Static_assert(WM_SETTINGS_BACKUP_ADDRESS == WM_SETTINGS_MAIN_ADDRESS + WM_SETTINGS_PAGE_SIZE,
               "Adjacent settings pages");
_Static_assert(WM_SETTINGS_BACKUP_ADDRESS + WM_SETTINGS_PAGE_SIZE == 0x08020000UL,
               "Settings must occupy the last two pages");

static bool replace_page(uint32_t address, const uint8_t* page);
static bool erase_and_check(uint32_t address);

// -----------------------------------------------------------------------------
// Public operations
// -----------------------------------------------------------------------------

bool wm_settings_flash_write(uint32_t address, const uint8_t* page)
{
    const uint8_t* target = wm_settings_flash_page(address);
    if (!target || !page)
    {
        return false;
    }

    /* Repair may copy from the opposite mirror. Never erase the source. */
    uintptr_t src = (uintptr_t)page;
    uintptr_t dst = (uintptr_t)target;
    if ((src < dst ? dst - src : src - dst) < WM_SETTINGS_PAGE_SIZE)
    {
        return false;
    }
    return replace_page(address, page);
}

bool wm_settings_flash_erase(uint32_t address)
{
    return wm_settings_flash_page(address) && replace_page(address, NULL);
}

const uint8_t* wm_settings_flash_page(uint32_t address)
{
    if (address != WM_SETTINGS_MAIN_ADDRESS && address != WM_SETTINGS_BACKUP_ADDRESS)
    {
        return NULL;
    }
    return (const uint8_t*)&REG8(address);
}

const uint8_t* wm_settings_factory_record(void)
{
    /* The stock calibration routine at 0x0800D4E4 commits stage 0x55
     * with four board-specific halfwords. Its ID address differs from
     * the USB serial number registers. Keep page 13 out of the writable
     * page lookup, including for a settings reset. */
    if (REG16(FACTORY_PAGE + 0x38) != 0x55U)
    {
        return NULL;
    }
    static const uint8_t offsets[] = {0, 4, 6, 10};
    static const uint8_t addends[] = {0x53, 0x57, 0x56, 0x56};
    for (unsigned i = 0; i < 4; ++i)
    {
        uint16_t id = REG16(FACTORY_ID_BASE + offsets[i]);
        if (REG16(FACTORY_PAGE + 0x30 + 2 * i) != (uint16_t)(id + addends[i]))
        {
            return NULL;
        }
    }
    return (const uint8_t*)&REG8(FACTORY_PAGE);
}

// -----------------------------------------------------------------------------
// Bank 0 operations
// -----------------------------------------------------------------------------

static bool replace_page(uint32_t address, const uint8_t* page)
{
    fmc_bank0_unlock();
    fmc_flag_clear(FMC_FLAG_BANK0_END);
    fmc_flag_clear(FMC_FLAG_BANK0_WPERR);
    fmc_flag_clear(FMC_FLAG_BANK0_PGERR);
    bool ok = !(FMC_CTL0 & FMC_CTL0_LK) && erase_and_check(address);

    /* Ascending halfwords put the CRC last. Verify each one before
     * advancing, including erased padding. NULL requests erase only. */
    for (uint32_t i = 0; ok && page && i < WM_SETTINGS_PAGE_SIZE; i += 2)
    {
        uint16_t value = page[i] | ((uint16_t)page[i + 1] << 8);
        /* An erased halfword already reads as 0xffff. Skip the programming step
         * for that value but still verify it below. */
        if (value != UINT16_MAX)
        {
            ok = fmc_halfword_program(address + i, value) == FMC_READY;
        }
        ok = ok && REG16(address + i) == value;
    }
    fmc_bank0_lock();
    return ok && (FMC_CTL0 & FMC_CTL0_LK);
}

static bool erase_and_check(uint32_t address)
{
    if (fmc_page_erase(address) != FMC_READY)
    {
        return false;
    }
    for (uint32_t i = 0; i < WM_SETTINGS_PAGE_SIZE; i += 2)
    {
        if (REG16(address + i) != UINT16_MAX)
        {
            return false;
        }
    }
    return true;
}
