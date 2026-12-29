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
    /* The slow and stream reference values may differ after manual edits. */
    .fast = {
        [WM_CURRENT] = {.a = {4000, {15555, 15500}}, .b = {90000, {63101, 63010}}, .has_zero = true},
        [WM_VOLTAGE] = {.a = {12000, {14999, 14821}}, .b = {30000, {37106, 36925}},
                        .has_zero = true, .zero_q4 = {400, 410}}
    },
    .fast_dual = true,
    .font_policy = WM_FONT_KNOB
};

static uint8_t main_page[SIZE], backup_page[SIZE];
static uint32_t operations[8];
static unsigned writes, fail_write, stop_after;
static bool corrupt_readback;
static uint32_t fail_erase;

static void test_codec_and_blank_boot(void);
static void test_v1_migration(void);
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
    test_v1_migration();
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
    assert(store.committed.fast_dual == WM_FAST_DUAL_ADC);
#if WM_FAST_DUAL_ADC
    /* Generation 1 read back from both mirrors on the calibration board. */
    assert(wm_store_save(&store, &store.committed) == WM_STORE_OK);
    assert(!memcmp(main_page, backup_page, SIZE));
    assert(wm_store_crc32(main_page, SIZE - 4) == 0x1F0E920CU);
    blank();
    assert(wm_store_boot(&store) == WM_STORE_OK && !store.has_record && writes == 0);
#endif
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
    assert(!store.committed.fast_dual && !store.committed.fast[WM_CURRENT].has_zero);
    for (unsigned i = 56; i < 96; ++i)
    {
        assert(main_page[i] == 0);
    }
    assert(wm_store_save(&store, &defaults) == WM_STORE_OK && writes == 2);
    assert(wm_store_save(&store, &calibrated) == WM_STORE_OK && writes == 4);

    /* Independently packed with Python struct and zlib.crc32 over 1020 bytes. */
    static const uint8_t fields[] = {
        0x57, 0x4D, 0x31, 0x35, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
        0x01, 0x1F, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xA5, 0x01, 0xFF, 0xFF,
        0x88, 0x13, 0x00, 0x00, 0xC7, 0x44, 0xFF, 0xFF, 0xA0, 0x86, 0x01, 0x00,
        0x39, 0xF2, 0xFF, 0xFF, 0xE0, 0x2E, 0x00, 0x00, 0x36, 0x3A, 0xFF, 0xFF,
        0x00, 0x7D, 0x00, 0x00, 0x4E, 0x9A, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
        0xA0, 0x0F, 0x00, 0x00, 0xC3, 0x3C, 0x8C, 0x3C, 0x90, 0x5F, 0x01, 0x00,
        0x7D, 0xF6, 0x22, 0xF6, 0x90, 0x01, 0x9A, 0x01, 0xE0, 0x2E, 0x00, 0x00,
        0x97, 0x3A, 0xE5, 0x39, 0x30, 0x75, 0x00, 0x00, 0xF2, 0x90, 0x3D, 0x90
    };
    assert(sizeof(fields) == 96 && !memcmp(main_page, fields, sizeof(fields)));
    for (unsigned i = 96; i < 1020; ++i)
    {
        assert(main_page[i] == 0xFF);
    }
    assert(!memcmp(main_page + 1020, "\x0A\x51\xB5\x01", 4));
    assert(!memcmp(main_page, backup_page, SIZE));
    assert(wm_store_boot(&store) == WM_STORE_OK && store.generation == 2 && writes == 4);
    assert(store.committed.channel[WM_CURRENT].has_zero);
    assert(store.committed.channel[WM_VOLTAGE].zero_q4 == 421);
    const wm_fast_cal_t *current = &store.committed.fast[WM_CURRENT];
    const wm_fast_cal_t *voltage = &store.committed.fast[WM_VOLTAGE];
    assert(store.committed.fast_dual && current->has_zero && voltage->has_zero);
    assert(current->zero_q4[0] == 0 && current->zero_q4[1] == 0);
    assert(current->b.value == 90000 && current->b.adc_q4[1] == 63010);
    assert(voltage->zero_q4[0] == 400 && voltage->zero_q4[1] == 410);
    assert(voltage->a.value == 12000 && voltage->a.adc_q4[0] == 14999);
    assert(wm_store_save(&store, &store.committed) == WM_STORE_OK && writes == 4);

    wm_settings_t partial = defaults;
    partial.fast[WM_VOLTAGE].a = voltage->a;
    assert(wm_store_save(&store, &partial) == WM_STORE_OK && writes == 6);
    assert(wm_store_boot(&store) == WM_STORE_OK && writes == 6);
    assert(!store.committed.fast_dual && !voltage->has_zero && !current->has_zero);
    assert(!current->a.value && voltage->a.value == 12000 && !voltage->b.value);
    assert(voltage->a.adc_q4[0] == 14999 && voltage->a.adc_q4[1] == 14821);
}

static void test_v1_migration(void)
{
    /* Independently packed with Python struct and zlib.crc32 over 1020 bytes. */
    static const uint8_t fields[] = {
        0x57, 0x4D, 0x31, 0x35, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
        0x01, 0x03, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xA5, 0x01, 0xFF, 0xFF,
        0x88, 0x13, 0x00, 0x00, 0xC7, 0x44, 0xFF, 0xFF, 0xA0, 0x86, 0x01, 0x00,
        0x39, 0xF2, 0xFF, 0xFF, 0xE0, 0x2E, 0x00, 0x00, 0x36, 0x3A, 0xFF, 0xFF,
        0x00, 0x7D, 0x00, 0x00, 0x4E, 0x9A, 0xFF, 0xFF
    };
    wm_store_t store;
    blank();
    memcpy(main_page, fields, sizeof(fields));
    memcpy(main_page + 1020, "\x63\xA1\xE5\x7C", 4);
    memcpy(backup_page, main_page, SIZE);
    assert(wm_store_boot(&store) == WM_STORE_OK && store.generation == 2 && writes == 0);
    assert(store.committed.font_policy == WM_FONT_KNOB && !store.committed.fast_dual);
    assert(store.committed.channel[WM_CURRENT].b.value == 100000);
    assert(store.committed.channel[WM_VOLTAGE].zero_q4 == 421);
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        const wm_fast_cal_t *fast = &store.committed.fast[i];
        assert(!fast->has_zero && !fast->a.value && !fast->b.value);
    }

    /* V2 flags and data are still reserved in v1. Repair the damaged
     * mirror with an exact copy without upgrading the good page. */
    main_page[13] |= 4;
    seal(main_page);
    assert(wm_store_boot(&store) == WM_STORE_OK && writes == 1 && operations[0] == MAIN);
    backup_page[56] = 0;
    seal(backup_page);
    assert(wm_store_boot(&store) == WM_STORE_OK && writes == 2 && operations[1] == BACKUP);
    assert(!memcmp(main_page, backup_page, SIZE) && !memcmp(main_page, fields, sizeof(fields)));

    /* An explicit save preserves the calibration, with all new data absent.
     * Recover via the v2 backup if main is still v1 after power loss. */
    uint8_t old[SIZE];
    memcpy(old, main_page, SIZE);
    assert(wm_store_save(&store, &store.committed) == WM_STORE_OK && writes == 4);
    assert(main_page[4] == 2 && store.generation == 3);
    assert(!memcmp(main_page + 12, fields + 12, sizeof(fields) - 12));
    assert(!memcmp(main_page + 1020, "\xA2\x25\x7F\x5B", 4));
    memcpy(main_page, old, SIZE);
    assert(wm_store_boot(&store) == WM_STORE_OK && writes == 5 && operations[4] == MAIN);
    assert(store.generation == 3 && !memcmp(main_page, backup_page, SIZE));
    assert(wm_store_save(&store, &store.committed) == WM_STORE_OK && writes == 5);
}

static void test_validation(void)
{
    wm_store_t store;
    blank();
    wm_store_boot(&store);
    wm_settings_t invalid = calibrated;
    invalid.channel[WM_CURRENT].b.value = 1;
    assert(wm_store_save(&store, &invalid) == WM_STORE_INVALID && writes == 0);
    invalid = defaults;
    invalid.fast_dual = true;
    assert(wm_store_save(&store, &invalid) == WM_STORE_INVALID && writes == 0);
    invalid = calibrated;
    invalid.fast[WM_CURRENT].a.adc_q4[1] = 0;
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
        {0, 0}, {4, 0}, {13, 0x3F}, {14, 0}, {18, 0}, {22, 0}, {30, 0},
        {54, 0}, {96, 0}, {1019, 0}, {13, 0x1D}, {29, 0xFF}, {37, 0},
        {13, 0x17}, {65, 0xFF}, {75, 0}, {95, 0}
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
    memcpy(main_page, good, SIZE);
    put32(main_page + 60, 0);  /* Fast A codes without a value. */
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
    main_page[4] = 3;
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
