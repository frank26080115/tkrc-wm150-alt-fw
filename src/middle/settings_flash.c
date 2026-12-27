/* GD32F103 bank 0 erase and programming for the two WM150 settings pages. */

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

_Static_assert(WM_SETTINGS_MAIN_ADDRESS % WM_SETTINGS_PAGE_SIZE == 0, "Page alignment");
_Static_assert(WM_SETTINGS_BACKUP_ADDRESS == WM_SETTINGS_MAIN_ADDRESS + WM_SETTINGS_PAGE_SIZE,
               "Adjacent settings pages");
_Static_assert(WM_SETTINGS_BACKUP_ADDRESS + WM_SETTINGS_PAGE_SIZE == 0x08020000UL,
               "Settings must occupy the last two pages");

static bool replace_page(uint32_t address, const uint8_t *page);
static bool erase_and_check(uint32_t address);

// -----------------------------------------------------------------------------
// Public operations
// -----------------------------------------------------------------------------

bool wm_settings_flash_write(uint32_t address, const uint8_t *page)
{
    const uint8_t *target = wm_settings_flash_page(address);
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

const uint8_t *wm_settings_flash_page(uint32_t address)
{
    if (address != WM_SETTINGS_MAIN_ADDRESS && address != WM_SETTINGS_BACKUP_ADDRESS)
    {
        return NULL;
    }
    return (const uint8_t *)&REG8(address);
}

// -----------------------------------------------------------------------------
// Bank 0 operations
// -----------------------------------------------------------------------------

static bool replace_page(uint32_t address, const uint8_t *page)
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
