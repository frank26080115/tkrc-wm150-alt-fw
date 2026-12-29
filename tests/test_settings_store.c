/* Exercise the production settings store with two RAM-backed flash pages. */

#include "settings_store.h"
#include "middle/settings_flash.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Independent page fixture and simulated flash
// -----------------------------------------------------------------------------

#define MAIN   0x0801F800U
#define BACKUP 0x0801FC00U
#define SIZE   1024U

static const wm_settings_t defaults = {.font_policy = WM_FONT_SMALL};
static const wm_settings_t calibrated = {
    .channel = {
        [WM_CURRENT] = {.a = {5000, 17607}, .b = {100000, 62009}, .has_zero = true},
        [WM_VOLTAGE] = {.a = {12000, 14902}, .b = {32000, 39502}, .has_zero = true, .zero_q4 = 421}
    },
    .font_policy = WM_FONT_KNOB
};

static uint8_t main_page[SIZE], backup_page[SIZE];
static uint32_t operations[8];
static unsigned writes, fail_write, stop_after;
static bool corrupt_readback;
static uint32_t fail_erase;

static void test_codec_and_blank_boot(void);
static void test_validation(void);
static void test_selection(void);
static void test_interrupted_save(void);
static void test_repair_and_retry(void);
static void test_destroy(void);
static void blank(void);
static void reset_faults(void);
static void set_generation(uint8_t *page, uint32_t generation);
static void seal(uint8_t *page);
static void put32(uint8_t *p, uint32_t value);
static uint8_t *lookup(uint32_t address);

// -----------------------------------------------------------------------------
// Host acceptance tests
// -----------------------------------------------------------------------------

int main(void)
{
    assert(WM_SETTINGS_PAGE_SIZE == SIZE);
    assert(WM_SETTINGS_MAIN_ADDRESS == MAIN && WM_SETTINGS_BACKUP_ADDRESS == BACKUP);
    test_codec_and_blank_boot();
    test_validation();
    test_selection();
    test_interrupted_save();
    test_repair_and_retry();
    test_destroy();
    puts("WM150 settings codec, mirror recovery, interruption and erase tests passed");
    return 0;
}

static void test_codec_and_blank_boot(void)
{
    assert(wm_store_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926U);
    wm_store_t store;
    blank();
    assert(wm_store_boot(&store) == WM_STORE_OK && !store.has_record && writes == 0);
    assert(store.committed.font_policy == WM_FONT_SMALL);
    assert(store.committed.channel[WM_CURRENT].has_zero && store.committed.channel[WM_VOLTAGE].has_zero);
    /* An explicit save with all points cleared must survive the next boot. */
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK);
    assert(writes == 2 && operations[0] == BACKUP && operations[1] == MAIN);
    assert(store.has_record && store.generation == 1);
    assert(store.boot_main == WM_PAGE_ERASED && store.boot_backup == WM_PAGE_ERASED);
    assert(wm_store_boot(&store) == WM_STORE_OK && store.has_record && writes == 2);
    assert(!store.committed.channel[WM_CURRENT].has_zero && !store.committed.channel[WM_VOLTAGE].has_zero);
    assert(main_page[12] == 2 && main_page[13] == 0);
    for (unsigned i = 16; i < 56; ++i)
    {
        bool reserved = (i < 24 ? i % 4 == 2 || i % 4 == 3 : i % 8 >= 6);
        assert(main_page[i] == (reserved ? 0xFF : 0));
    }
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK && writes == 2);
    assert(wm_store_save(&store, &calibrated) == WM_STORE_OK && writes == 4);

    /* Independently packed with Python struct and zlib.crc32 over 1020 bytes. */
    static const uint8_t fields[] = {
        0x57, 0x4D, 0x31, 0x35, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
        0x01, 0x03, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xA5, 0x01, 0xFF, 0xFF,
        0x88, 0x13, 0x00, 0x00, 0xC7, 0x44, 0xFF, 0xFF, 0xA0, 0x86, 0x01, 0x00,
        0x39, 0xF2, 0xFF, 0xFF, 0xE0, 0x2E, 0x00, 0x00, 0x36, 0x3A, 0xFF, 0xFF,
        0x00, 0x7D, 0x00, 0x00, 0x4E, 0x9A, 0xFF, 0xFF
    };
    assert(sizeof(fields) == 56 && !memcmp(main_page, fields, sizeof(fields)));
    for (unsigned i = 56; i < 1020; ++i)
    {
        assert(main_page[i] == 0xFF);
    }
    assert(!memcmp(main_page + 1020, "\x63\xA1\xE5\x7C", 4));
    assert(!memcmp(main_page, backup_page, SIZE));
    assert(wm_store_boot(&store) == WM_STORE_OK && store.generation == 2 && writes == 4);
    assert(store.committed.channel[WM_CURRENT].has_zero);
    assert(store.committed.channel[WM_VOLTAGE].zero_q4 == 421);
    assert(wm_store_save(&store, &store.committed) == WM_STORE_OK && writes == 4);
}

static void test_validation(void)
{
    wm_store_t store;
    blank();
    wm_store_boot(&store);
    wm_settings_t invalid = calibrated;
    invalid.channel[WM_CURRENT].b.value = 1;
    assert(wm_store_save(&store, &invalid) == WM_STORE_INVALID && writes == 0);
    assert(wm_store_save(&store, &calibrated) == WM_STORE_OK);
    uint8_t good[SIZE];
    memcpy(good, main_page, SIZE);
    reset_faults();
    memset(backup_page, 0, SIZE);
    for (unsigned bad = 4; bad <= 255; ++bad)
    {
        main_page[12] = (uint8_t)bad;
        seal(main_page);
        assert(wm_store_boot(&store) == WM_STORE_CORRUPT);
        assert(!store.has_record && store.committed.font_policy == WM_FONT_SMALL);
    }

    /* Corrupt magic, schema, flags, padding, zero presence and reference pairs
     * independently. Even a correct CRC must not make these records usable. */
    static const struct { unsigned offset; uint8_t byte; } bad[] = {
        {0, 0}, {4, 0}, {13, 7}, {14, 0}, {18, 0}, {22, 0}, {30, 0},
        {54, 0}, {56, 0}, {1019, 0}, {13, 1}, {29, 0xFF}, {37, 0}
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
    {
        memcpy(main_page, good, SIZE);
        main_page[bad[i].offset] = bad[i].byte;
        seal(main_page);
        assert(wm_store_boot(&store) == WM_STORE_CORRUPT);
    }
    memcpy(main_page, good, SIZE);
    put32(main_page + 24, 0);
    seal(main_page);
    assert(wm_store_boot(&store) == WM_STORE_CORRUPT);
    assert(writes == 0 && !store.has_record);
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK && store.generation == 1);
}

static void test_selection(void)
{
    wm_store_t store;
    blank();
    wm_store_boot(&store);
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK);
    reset_faults();
    main_page[0x3FC] ^= 1;
    assert(wm_store_boot(&store) == WM_STORE_OK && writes == 1 && operations[0] == MAIN);
    assert(store.boot_main == WM_PAGE_INVALID && store.boot_backup == WM_PAGE_VALID);
    assert(store.main == WM_PAGE_VALID && store.backup == WM_PAGE_VALID);
    backup_page[12] ^= 1;
    assert(wm_store_boot(&store) == WM_STORE_OK && writes == 2 && operations[1] == BACKUP);
    assert(store.boot_main == WM_PAGE_VALID && store.boot_backup == WM_PAGE_INVALID);
    assert(!memcmp(main_page, backup_page, SIZE) && store.generation == 1);

    reset_faults();
    backup_page[12] = 3;
    seal(backup_page);
    assert(wm_store_boot(&store) == WM_STORE_CONFLICT && store.committed.font_policy == 2);
    assert(wm_store_save(&store, &calibrated) == WM_STORE_CONFLICT);
    set_generation(backup_page, 0x80000001U);
    assert(wm_store_boot(&store) == WM_STORE_CONFLICT && store.generation == 1 && writes == 0);
    set_generation(main_page, UINT32_MAX);
    set_generation(backup_page, 0);
    assert(wm_store_boot(&store) == WM_STORE_OK && store.generation == 0);
    assert(store.committed.font_policy == 3 && writes == 1 && operations[0] == MAIN);
    set_generation(backup_page, UINT32_MAX);
    assert(wm_store_boot(&store) == WM_STORE_OK && writes == 2 && operations[1] == BACKUP);
    set_generation(main_page, UINT32_MAX);
    set_generation(backup_page, UINT32_MAX);
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK && store.generation == 0);

    reset_faults();
    main_page[4] = 2;
    main_page[12] = 200;  /* New schema may use different field encodings. */
    seal(main_page);
    assert(wm_store_boot(&store) == WM_STORE_NEWER && store.has_record);
    assert(store.main == WM_PAGE_NEWER && store.committed.font_policy == 2);
    memset(backup_page, 0xFF, SIZE);
    assert(wm_store_boot(&store) == WM_STORE_NEWER && !store.has_record);
    assert(wm_store_save(&store, &defaults) == WM_STORE_NEWER && writes == 0);
    assert(wm_store_destroy(&store) == WM_STORE_OK);
}

static void test_interrupted_save(void)
{
    wm_store_t store;
    blank();
    wm_store_boot(&store);
    fail_write = 1;
    stop_after = 1022;  /* No old record and a torn first CRC. */
    assert(wm_store_save(&store, &calibrated) == WM_STORE_IO_ERROR);
    assert(!store.has_record && store.health == WM_STORE_CORRUPT);
    reset_faults();
    assert(wm_store_boot(&store) == WM_STORE_CORRUPT && writes == 0);
    assert(store.committed.font_policy == WM_FONT_SMALL);

    assert(wm_store_save(&store, &defaults) == WM_STORE_OK);
    uint8_t old[SIZE], next[SIZE];
    memcpy(old, main_page, SIZE);
    assert(wm_store_save(&store, &calibrated) == WM_STORE_OK);
    memcpy(next, main_page, SIZE);

    /* Interrupt after each erase and every programmed halfword, including
     * the last CRC halfword just before a successful acknowledgement. */
    for (unsigned page = 1; page <= 2; ++page)
    {
        for (unsigned cut = 0; cut <= SIZE; cut += 2)
        {
            if (cut && next[cut - 2] == 255 && next[cut - 1] == 255)
            {
                continue;
            }
            memcpy(main_page, old, SIZE);
            memcpy(backup_page, old, SIZE);
            reset_faults();
            assert(wm_store_boot(&store) == WM_STORE_OK);
            fail_write = page;
            stop_after = cut;
            assert(wm_store_save(&store, &calibrated) != WM_STORE_OK && writes == page);
            bool durable = page == 2 || cut == SIZE;
            assert(store.generation == (durable ? 2 : 1));
            assert(!memcmp(page == 1 ? main_page : backup_page, page == 1 ? old : next, SIZE));
            reset_faults();
            assert(wm_store_boot(&store) == WM_STORE_OK);
            assert(!memcmp(main_page, durable ? next : old, SIZE));
            assert(!memcmp(main_page, backup_page, SIZE));
            assert(writes == (page == 2 && cut == SIZE ? 0U : 1U));
        }
    }
}

static void test_repair_and_retry(void)
{
    wm_store_t store;
    blank();
    wm_store_boot(&store);
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK);
    reset_faults();
    corrupt_readback = true;
    assert(wm_store_save(&store, &calibrated) == WM_STORE_DEGRADED);
    assert(writes == 1 && operations[0] == BACKUP && store.generation == 1);
    reset_faults();
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK && store.generation == 1);
    assert(writes == 1 && operations[0] == BACKUP);

    reset_faults();
    fail_write = 2;
    assert(wm_store_save(&store, &calibrated) == WM_STORE_DEGRADED);
    assert(store.generation == 2 && store.committed.font_policy == WM_FONT_KNOB);
    reset_faults();
    fail_write = 1;
    assert(wm_store_boot(&store) == WM_STORE_DEGRADED && writes == 1 && operations[0] == MAIN);
    assert(store.generation == 2 && store.backup == WM_PAGE_VALID);
    reset_faults();
    fail_write = 1;
    assert(wm_store_save(&store, &defaults) == WM_STORE_DEGRADED && writes == 1);
    assert(operations[0] == MAIN && store.generation == 2);
    reset_faults();
    fail_write = 1;
    stop_after = SIZE; /* Main repaired, but controller status failed. */
    assert(wm_store_save(&store, &defaults) == WM_STORE_IO_ERROR && writes == 1);
    assert(store.health == WM_STORE_OK && store.generation == 2);
    memset(main_page, 0xFF, SIZE);
    reset_faults();
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK && store.generation == 3);
    assert(writes == 3 && operations[0] == MAIN && operations[1] == BACKUP && operations[2] == MAIN);
}

static void test_destroy(void)
{
    wm_store_t store;
    blank();
    wm_store_boot(&store);
    assert(wm_store_save(&store, &calibrated) == WM_STORE_OK);
    for (unsigned i = 0; i < 2; ++i)
    {
        reset_faults();
        fail_erase = i ? BACKUP : MAIN;
        assert(wm_store_destroy(&store) == WM_STORE_IO_ERROR && writes == 2);
        assert(store.has_record && !store.destroyed && store.health == WM_STORE_DEGRADED);
        assert((i ? store.backup : store.main) == WM_PAGE_VALID);
        assert((i ? store.main : store.backup) == WM_PAGE_ERASED);
        reset_faults();
        assert(wm_store_boot(&store) == WM_STORE_OK && writes == 1 && store.generation == 1);
    }
    assert(wm_store_destroy(&store) == WM_STORE_OK && !store.has_record && store.destroyed);
    assert(wm_store_save(&store, &calibrated) == WM_STORE_DESTROYED);
    reset_faults();
    assert(wm_store_boot(&store) == WM_STORE_OK && !store.has_record && writes == 0);
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK && store.generation == 1);
}

// -----------------------------------------------------------------------------
// Simulated page operations
// -----------------------------------------------------------------------------

const uint8_t *wm_settings_factory_record(void)
{
    return NULL;
}

const uint8_t *wm_settings_flash_page(uint32_t address)
{
    return lookup(address);
}

bool wm_settings_flash_write(uint32_t address, const uint8_t *page)
{
    uint8_t *target = lookup(address);
    assert(page != target);
    if (!wm_settings_flash_erase(address) || (fail_write == writes && stop_after == 0))
    {
        return false;
    }
    for (unsigned i = 0; i < SIZE; i += 2)
    {
        memcpy(target + i, page + i, 2);
        if (fail_write == writes && stop_after == i + 2)
        {
            return false;
        }
    }
    if (corrupt_readback)
    {
        target[11] ^= 1;
    }
    return true;
}

bool wm_settings_flash_erase(uint32_t address)
{
    uint8_t *target = lookup(address);
    assert(writes < sizeof(operations) / sizeof(operations[0]));
    operations[writes++] = address;
    if (fail_erase == address)
    {
        return false;
    }
    memset(target, 0xFF, SIZE);
    return true;
}

static uint8_t *lookup(uint32_t address)
{
    assert(address == MAIN || address == BACKUP);
    return address == MAIN ? main_page : backup_page;
}

// -----------------------------------------------------------------------------
// Fixture helpers
// -----------------------------------------------------------------------------

static void blank(void)
{
    memset(main_page, 0xFF, SIZE);
    memset(backup_page, 0xFF, SIZE);
    reset_faults();
}

static void reset_faults(void)
{
    writes = fail_write = stop_after = fail_erase = 0;
    corrupt_readback = false;
}

static void set_generation(uint8_t *page, uint32_t generation)
{
    put32(page + 8, generation);
    seal(page);
}

static void seal(uint8_t *page)
{
    put32(page + 1020, wm_store_crc32(page, 1020));
}

static void put32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
    {
        p[i] = (uint8_t)(value >> (8 * i));
    }
}
