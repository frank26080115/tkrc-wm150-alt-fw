/* Exercise the production page driver against a simulated bank 0 controller. */

#include "gd32f10x_fmc.h"
#include "middle/settings_flash.h"
#include "settings_store.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Simulated bank and function prototypes
// -----------------------------------------------------------------------------

enum { NORMAL, LOCKED, ERASE_ERROR, BAD_ERASE, PROGRAM_ERROR, BAD_PROGRAM };
static int fault;
static uint32_t expected_page, erased_page, fail_at, last_write, program_count;
static unsigned unlocks, locks, flags;
static uint16_t flash[1024];
static uint8_t image[1024];
uint32_t mock_control = FMC_CTL0_LK;

static void test_address_guard(void);
static void test_mirror_copy(void);
static void test_fmc_failures(void);
static void test_store_on_fmc(void);

// -----------------------------------------------------------------------------
// Page operations
// -----------------------------------------------------------------------------

int main(void)
{
    test_address_guard();
    test_mirror_copy();
    test_fmc_failures();
    test_store_on_fmc();
    assert(unlocks == locks && mock_control == FMC_CTL0_LK);
    puts("WM150 settings flash driver tests passed");
    return 0;
}

static void test_address_guard(void)
{
    assert(WM_SETTINGS_MAIN_ADDRESS == 0x0801f800 && WM_SETTINGS_BACKUP_ADDRESS == 0x0801fc00);
    assert(WM_SETTINGS_PAGE_SIZE == sizeof(image));
    for (uint32_t address = 0x08000000; address <= 0x08020000; ++address)
    {
        if (address == 0x0801f800 || address == 0x0801fc00)
        {
            continue;
        }
        assert(!wm_settings_flash_page(address));
        assert(!wm_settings_flash_erase(address));
        assert(!wm_settings_flash_write(address, image));
    }
    const uint8_t *primary = wm_settings_flash_page(WM_SETTINGS_MAIN_ADDRESS);
    assert(!wm_settings_flash_write(WM_SETTINGS_MAIN_ADDRESS, NULL));
    assert(!wm_settings_flash_write(WM_SETTINGS_MAIN_ADDRESS, primary));
    assert(!wm_settings_flash_write(WM_SETTINGS_BACKUP_ADDRESS, primary + 1));
    assert(!wm_settings_flash_write(UINT32_MAX, image));
    assert(!wm_settings_flash_erase(0));
    assert(unlocks == 0);
}

static void test_mirror_copy(void)
{
    memset(image, 0xff, sizeof(image));
    memcpy(image, "WM15", 4);
    memcpy(image + 1020, "CRC!", 4);
    expected_page = WM_SETTINGS_BACKUP_ADDRESS;
    assert(wm_settings_flash_write(expected_page, image));
    assert(program_count == 4 && last_write == expected_page + 1022);
    const uint8_t *backup = wm_settings_flash_page(expected_page);
    assert(memcmp(backup, image, sizeof(image)) == 0);

    expected_page = WM_SETTINGS_MAIN_ADDRESS;
    assert(wm_settings_flash_write(expected_page, backup));
    assert(program_count == 4 && last_write == expected_page + 1022);
    assert(memcmp(wm_settings_flash_page(expected_page), image, sizeof(image)) == 0);
    assert(wm_settings_flash_erase(expected_page));
    assert(program_count == 0 && memcmp(backup, image, sizeof(image)) == 0);
}

static void test_fmc_failures(void)
{
    expected_page = WM_SETTINGS_MAIN_ADDRESS;
    memset(image, 0x55, sizeof(image));
    for (fault = LOCKED; fault <= BAD_ERASE; ++fault)
    {
        assert(!wm_settings_flash_erase(expected_page));
        assert(!wm_settings_flash_write(expected_page, image));
        assert(program_count == 0);
    }
    for (fault = PROGRAM_ERROR; fault <= BAD_PROGRAM; ++fault)
    {
        for (uint32_t i = 0; i < sizeof(image); i += 2)
        {
            fail_at = expected_page + i;
            assert(!wm_settings_flash_write(expected_page, image));
            assert(program_count == i / 2 + 1 && last_write == fail_at);
        }
    }
}

static void test_store_on_fmc(void)
{
    wm_store_t store;
    memset(flash, 0xff, sizeof(flash));
    expected_page = 0;  /* The store selects either legal page. */
    fault = NORMAL;
    assert(wm_store_boot(&store) == WM_STORE_OK && !store.has_record);
    wm_settings_t settings = store.committed;
    settings.font_policy = WM_FONT_LARGE;

    /* Interrupt the backup CRC, then retry the initial save. */
    fault = PROGRAM_ERROR;
    fail_at = WM_SETTINGS_BACKUP_ADDRESS + 1020;
    assert(wm_store_save(&store, &settings) != WM_STORE_OK && !store.has_record);
    assert(wm_store_boot(&store) == WM_STORE_CORRUPT);
    fault = NORMAL;
    assert(wm_store_save(&store, &settings) == WM_STORE_OK);
    assert(wm_store_boot(&store) == WM_STORE_OK && store.committed.font_policy == WM_FONT_LARGE);

    /* Losing the main CRC leaves the newer backup available for repair. */
    fault = BAD_PROGRAM;
    fail_at = WM_SETTINGS_MAIN_ADDRESS + 1022;
    settings.font_policy = WM_FONT_KNOB;
    assert(wm_store_save(&store, &settings) == WM_STORE_DEGRADED);
    fault = NORMAL;
    assert(wm_store_boot(&store) == WM_STORE_OK && store.committed.font_policy == WM_FONT_KNOB);
    assert(memcmp(flash, flash + 512, 1024) == 0);
    assert(wm_store_destroy(&store) == WM_STORE_OK && store.destroyed);
    assert(wm_store_boot(&store) == WM_STORE_OK && !store.has_record);
}

// -----------------------------------------------------------------------------
// GD32 FMC double
// -----------------------------------------------------------------------------

uint16_t *mock_halfword(uint32_t address)
{
    assert(address >= 0x0801f800 && address < 0x08020000 && address % 2 == 0);
    return &flash[(address - 0x0801f800) / 2];
}

void fmc_bank0_unlock(void)
{
    assert(mock_control == FMC_CTL0_LK && unlocks == locks);
    ++unlocks;
    mock_control = fault == LOCKED ? FMC_CTL0_LK : 0;
    flags = 0;
    erased_page = 0;
    program_count = 0;
    last_write = 0;
}

void fmc_bank0_lock(void)
{
    mock_control = FMC_CTL0_LK;
    ++locks;
    assert(locks == unlocks);
}

void fmc_flag_clear(uint32_t flag)
{
    flags |= 1U << flag;
}

int fmc_page_erase(uint32_t address)
{
    assert((address == 0x0801f800 || address == 0x0801fc00) && mock_control == 0);
    assert(!expected_page || address == expected_page);
    assert(flags == ((1U << FMC_FLAG_BANK0_END) | (1U << FMC_FLAG_BANK0_PGERR) |
                     (1U << FMC_FLAG_BANK0_WPERR)));
    if (fault == ERASE_ERROR)
    {
        return FMC_PGERR;
    }
    erased_page = address;
    memset(mock_halfword(address), 0xff, sizeof(image));
    if (fault == BAD_ERASE)
    {
        REG16(address + 1022) = 0;
    }
    return FMC_READY;
}

int fmc_halfword_program(uint32_t address, uint16_t value)
{
    assert(mock_control == 0 && address >= erased_page && address < erased_page + 1024);
    assert(address > last_write && REG16(address) == UINT16_MAX && value != UINT16_MAX);
    ++program_count;
    last_write = address;
    if ((fault == PROGRAM_ERROR || fault == BAD_PROGRAM) && address == fail_at)
    {
        return fault == PROGRAM_ERROR ? FMC_PGERR : FMC_READY;
    }
    REG16(address) = value;
    return FMC_READY;
}
