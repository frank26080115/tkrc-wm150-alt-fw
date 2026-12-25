/* WM150 persistent records. Only the two stock record pages are writable. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "middle/flash.h"

#include "wm_config.h"
#include "wm_hardware.h"

#include "gd32f10x_fmc.h"
#include <string.h>

// -----------------------------------------------------------------------------
// Flash layout
// -----------------------------------------------------------------------------

_Static_assert(sizeof(wm_calibration_t) == 60, "Factory calibration size");
_Static_assert(offsetof(wm_calibration_t, current_10a) == 0x0C, "10 A point");
_Static_assert(offsetof(wm_calibration_t, voltage_at_5a) == 0x10, "Voltage point");
_Static_assert(offsetof(wm_calibration_t, upper_span) == 0x1C, "Upper span");
_Static_assert(offsetof(wm_calibration_t, upper_intercept) == 0x24, "Upper intercept");
_Static_assert(offsetof(wm_calibration_t, knob_min) == 0x2C, "Knob endpoints");
_Static_assert(offsetof(wm_calibration_t, board_id) == 0x30, "Board identifier");
_Static_assert(offsetof(wm_calibration_t, stage) == 0x38, "Calibration progress");
_Static_assert(sizeof(wm_config_t) == 20, "Operating record size");
_Static_assert(offsetof(wm_config_t, marker) == 0x12, "Operating record marker");

static bool config_save_pending;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static bool save_record(uintptr_t address, const void *record, size_t size);
static bool is_erased(uintptr_t address, size_t size);

// -----------------------------------------------------------------------------
// Operating configuration
// -----------------------------------------------------------------------------

void load_operating_config(wm_config_t *config)
{
    memcpy(config, (const void *)WM_SETTINGS_FLASH_ADDRESS, sizeof(*config));
    config_save_pending = false;
    if (config->marker != WM_CONFIG_MARKER)
    {
        *config = (wm_config_t){
            .unknown_00 = 20000,
            .tone = WM_DEFAULT_TONE,
            .marker = WM_CONFIG_MARKER
        };
        /* Use defaults in RAM for unknown data. Initialize only a blank page. */
        config_save_pending = is_erased(WM_SETTINGS_FLASH_ADDRESS, WM_FLASH_PAGE_SIZE);
    }
    config->unknown_02 = 10;
    config->low_voltage_mv = WM_LOW_VOLTAGE_MV;
}

bool save_operating_config_if_pending(const wm_config_t *config)
{
    if (!config_save_pending)
    {
        return true;
    }
    config_save_pending = false;
    return save_record(WM_SETTINGS_FLASH_ADDRESS, config, sizeof(*config));
}

// -----------------------------------------------------------------------------
// Factory calibration
// -----------------------------------------------------------------------------

bool load_factory_calibration(wm_calibration_t *cal)
{
    memcpy(cal, (const void *)WM_CALIBRATION_FLASH_ADDRESS, sizeof(*cal));
    return !is_erased(WM_CALIBRATION_FLASH_ADDRESS, WM_FLASH_PAGE_SIZE);
}

bool save_factory_calibration(const wm_calibration_t *cal)
{
    return save_record(WM_CALIBRATION_FLASH_ADDRESS, cal, sizeof(*cal));
}

/* Same four board-dependent halfwords as the check at 0x0800D508. */
void read_calibration_id(uint16_t id[4])
{
    const volatile uint16_t *words = (const volatile uint16_t *)WM_CALIBRATION_ID_ADDRESS;
    id[0] = (uint16_t)(words[0] + 0x53U);
    id[1] = (uint16_t)(words[2] + 0x57U);
    id[2] = (uint16_t)(words[3] + 0x56U);
    id[3] = (uint16_t)(words[5] + 0x56U);
}

// -----------------------------------------------------------------------------
// Page programming
// -----------------------------------------------------------------------------

static bool save_record(uintptr_t address, const void *record, size_t size)
{
    /* Never erase unrecognized bytes beyond the record. */
    if (!is_erased(address + size, WM_FLASH_PAGE_SIZE - size))
    {
        return false;
    }

    const uint8_t *bytes = record;
    bool erase = !is_erased(address, size);
    fmc_bank0_unlock();
    fmc_flag_clear(FMC_FLAG_BANK0_END);
    fmc_flag_clear(FMC_FLAG_BANK0_WPERR);
    fmc_flag_clear(FMC_FLAG_BANK0_PGERR);

    bool ok = !erase || fmc_page_erase(address) == FMC_READY;
    for (size_t offset = 0; ok && offset < size; offset += sizeof(uint16_t))
    {
        uint16_t value;
        memcpy(&value, bytes + offset, sizeof(value));
        if (value != UINT16_MAX)
        {
            ok = fmc_halfword_program(address + offset, value) == FMC_READY;
        }
        ok = ok && *(const volatile uint16_t *)(address + offset) == value;
    }
    fmc_bank0_lock();
    return ok;
}

static bool is_erased(uintptr_t address, size_t size)
{
    const volatile uint8_t *bytes = (const volatile uint8_t *)address;
    for (size_t i = 0; i < size; ++i)
    {
        if (bytes[i] != UINT8_MAX)
        {
            return false;
        }
    }
    return true;
}
