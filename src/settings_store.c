/*
 * The meter keeps two copies of its settings so it can recover if power fails during a save.
 * At startup this file checks each copy for damage, compares their generation numbers and
 * chooses the newest usable one. It also handles missing settings and repairs a damaged copy
 * when possible. The actual steps for erasing and writing a flash page live in
 * middle/settings_flash.c.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "settings_store.h"

#include "meter_curve.h"
#include "middle/settings_flash.h"
#include <string.h>

// -----------------------------------------------------------------------------
// Page format
// -----------------------------------------------------------------------------

#define SETTINGS_MAGIC   0x35314D57U
#define SETTINGS_VERSION 2U
/* V2 extends the zero flags and appends two channel records to the v1
 * payload. Each contains zero, A and B in [10 kHz, 100 kHz] order. */
#define FAST_ZERO_BIT  2U
#define FAST_DUAL_FLAG (1U << 4)
#define FAST_OFFSET    0x38U
#define FAST_STRIDE    20U
#define V2_END         (FAST_OFFSET + WM_CHANNEL_COUNT * FAST_STRIDE)
#define CRC_OFFSET     0x3FCU
#define MAIN_PAGE      WM_SETTINGS_MAIN_ADDRESS
#define BACKUP_PAGE    WM_SETTINGS_BACKUP_ADDRESS

_Static_assert(CRC_OFFSET + 4 == WM_SETTINGS_PAGE_SIZE, "Settings CRC must be last");
_Static_assert(WM_CURRENT == 0 && WM_VOLTAGE == 1 && WM_CHANNEL_COUNT == 2,
               "Channel order determines flash offsets and zero flags");

/* One foreground writer. Keep the page off the interruptible call stack. */
static uint8_t image[WM_SETTINGS_PAGE_SIZE];

/* First-board measurements in docs/bench-measurements.md. ADC coordinates
 * are absolute counts multiplied by 16. Each build uses the meter curve
 * from the same bench session as its stream calibration, if available. */
static const wm_settings_t board_defaults = {
#if WM_FAST_DUAL_ADC
    .channel =
        {
            [WM_CURRENT] =
                {
                    .has_zero = true,
                    .zero_q4  = 1584U,
                    .a        = {.value = 1000U, .adc_q4 = 1867U},
                    .b        = {.value = 5000U, .adc_q4 = 2999U},
                },
            [WM_VOLTAGE] =
                {
                    .has_zero = true,
                    .zero_q4  = 301U,
                    .a        = {.value = 24186U, .adc_q4 = 29883U},
                },
        },
    /* Paired codes are ordered 10 kHz, 100 kHz. */
    .fast =
        {
            [WM_CURRENT] =
                {
                    .has_zero = true,
                    .zero_q4  = {1522U, 1824U},
                    .a        = {.value = 1000U, .adc_q4 = {1808U, 2102U}},
                    .b        = {.value = 5000U, .adc_q4 = {2944U, 3212U}},
                },
            [WM_VOLTAGE] =
                {
                    .has_zero = true,
                    .zero_q4  = {33U, 326U},
                    .a        = {.value = 24186U, .adc_q4 = {29837U, 29575U}},
                },
        },
    .fast_dual = true,
#else
    .channel =
        {
            [WM_CURRENT] =
                {
                    .has_zero = true,
                    .zero_q4  = 1597U,
                    .a        = {.value = 1000U, .adc_q4 = 1882U},
                    .b        = {.value = 5000U, .adc_q4 = 3017U},
                },
            [WM_VOLTAGE] =
                {
                    .has_zero = true,
                    .zero_q4  = 294U,
                    .a        = {.value = 24182U, .adc_q4 = 29885U},
                },
        },
#endif
    .font_policy = WM_FONT_SMALL};

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static uint32_t          select_pages(wm_store_t* store);
static bool              import_factory_current(wm_settings_t* settings);
static uint32_t          factory_estimate_ma(uint32_t delta);
static wm_store_result_t repair(wm_store_t* store, uint32_t source);
static wm_store_result_t write_failed(wm_store_t* store);
static bool              write_verified(uint32_t target, const uint8_t* page);
static void              encode(const wm_settings_t* settings, uint32_t generation);
static wm_page_state_t   decode(const uint8_t* page, wm_settings_t* settings);
static bool              erased(const uint8_t* bytes, size_t size);
static uint16_t          read16(const uint8_t* p);
static uint32_t          read32(const uint8_t* p);
static void              write16(uint8_t* p, uint16_t value);
static void              write32(uint8_t* p, uint32_t value);

// -----------------------------------------------------------------------------
// Public operations
// -----------------------------------------------------------------------------

wm_store_result_t wm_store_boot(wm_store_t* store)
{
    *store             = (wm_store_t){0};
    uint32_t source    = select_pages(store);
    store->boot_main   = store->main;
    store->boot_backup = store->backup;
    /* DEGRADED means we know which copy to trust and the other needs repair. This
     * is the one automatic write at boot. A board with two blank pages can use
     * defaults entirely in RAM. */
    if (store->health == WM_STORE_DEGRADED)
    {
        return repair(store, source);
    }
    return store->health;
}

wm_store_result_t wm_store_save(wm_store_t* store, const wm_settings_t* candidate)
{
    if (store->destroyed)
    {
        return WM_STORE_DESTROYED;
    }
    if (!candidate || !wm_curves_prepare(NULL, candidate))
    {
        return WM_STORE_INVALID;
    }

    /* A caller may pass &store->committed. Recheck both pages before
     * deciding which copy can safely be erased, even on a retry. */
    wm_settings_t requested = *candidate;
    uint32_t      source    = select_pages(store);
    /* Refuse to overwrite a format we cannot read or two different copies whose
     * order we cannot establish. Either could contain newer settings. */
    if (store->health == WM_STORE_NEWER || store->health == WM_STORE_CONFLICT)
    {
        return store->health;
    }
    if (source)
    {
        encode(&requested, store->generation);
        /* Saving the same values again can skip both erases unless one copy needs
         * repair. Compare with the current generation before incrementing it. */
        if (memcmp(image, wm_settings_flash_page(source), sizeof(image)) == 0)
        {
            return store->health == WM_STORE_DEGRADED ? repair(store, source) : WM_STORE_OK;
        }

        /* Never erase a newer or sole backup before main is current. */
        if (source == BACKUP_PAGE)
        {
            wm_store_result_t result = repair(store, source);
            if (result != WM_STORE_OK)
            {
                return result;
            }
        }
    }

    encode(&requested, store->generation + 1U);
    /* Write and verify the backup first. The short circuit leaves main untouched
     * if that fails. A power loss during the second write leaves a verified backup
     * for the next boot. */
    if (!write_verified(BACKUP_PAGE, image) || !write_verified(MAIN_PAGE, image))
    {
        return write_failed(store);
    }
    select_pages(store);
    return store->health;
}

wm_store_result_t wm_store_destroy(wm_store_t* store)
{
    /* Attempt both erases. A surviving page remains recoverable on reboot. */
    bool backup_ok = wm_settings_flash_erase(BACKUP_PAGE);
    bool main_ok   = wm_settings_flash_erase(MAIN_PAGE);
    select_pages(store);
    if (store->main != WM_PAGE_ERASED || store->backup != WM_PAGE_ERASED)
    {
        return WM_STORE_IO_ERROR;
    }
    store->destroyed = true;
    store->health    = WM_STORE_DESTROYED;
    return main_ok && backup_ok ? WM_STORE_OK : WM_STORE_IO_ERROR;
}

// -----------------------------------------------------------------------------
// Mirror selection and verification
// -----------------------------------------------------------------------------

/* Return the chosen mirror address, or zero for a RAM-only fallback.
 * Keep physical page status separate from the chosen RAM values. */
static uint32_t select_pages(wm_store_t* store)
{
    const uint8_t* main   = wm_settings_flash_page(MAIN_PAGE);
    const uint8_t* backup = wm_settings_flash_page(BACKUP_PAGE);
    /* Acquisition is paused and saves have already copied their candidate.
     * Decode main in place to keep only one spare settings record on stack. */
    wm_settings_t alternate;
    store->health          = WM_STORE_OK;
    store->main            = decode(main, &store->committed);
    store->backup          = decode(backup, &alternate);
    bool main_valid        = store->main == WM_PAGE_VALID;
    bool backup_valid      = store->backup == WM_PAGE_VALID;
    bool use_backup        = !main_valid && backup_valid;
    store->has_record      = main_valid || backup_valid;
    store->factory_current = false;

    if (store->main == WM_PAGE_NEWER || store->backup == WM_PAGE_NEWER)
    {
        store->health = WM_STORE_NEWER;
    }
    else if (!store->has_record)
    {
        store->health =
            (store->main == WM_PAGE_ERASED && store->backup == WM_PAGE_ERASED) ? WM_STORE_OK : WM_STORE_CORRUPT;
    }
    else if (!main_valid || !backup_valid)
    {
        store->health = WM_STORE_DEGRADED;
    }
    else if (memcmp(main, backup, WM_SETTINGS_PAGE_SIZE) != 0)
    {
        /* The generation counter wraps from 0xffffffff to zero. Subtracting
         * unsigned values makes that a one-step advance. Equal generations with
         * different contents, or numbers exactly half a turn apart, have no clear
         * winner. */
        uint32_t delta = read32(backup + 8) - read32(main + 8);
        if (delta == 0 || delta == 0x80000000U)
        {
            store->health = WM_STORE_CONFLICT;
        }
        else
        {
            use_backup    = delta < 0x80000000U;
            store->health = WM_STORE_DEGRADED;
        }
    }
    if (!store->has_record)
    {
        /* Only look for the original ToolkitRC calibration when neither of our
         * pages is usable. A deliberately cleared point in a saved record must
         * stay cleared. */
        store->factory_current = import_factory_current(&store->committed);
        if (!store->factory_current)
        {
            store->committed = board_defaults;
        }
        store->generation = 0;
        return 0;
    }
    if (use_backup)
    {
        store->committed = alternate;
    }
    store->generation = read32((use_backup ? backup : main) + 8);
    return use_backup ? BACKUP_PAGE : MAIN_PAGE;
}

static bool import_factory_current(wm_settings_t* settings)
{
    const uint8_t* record = wm_settings_factory_record();
    if (!record)
    {
        return false;
    }

    /* Each point is a trimmed mean of 64-sample sums. The stock firmware
     * also recorded voltage during the 5 A step, without a reference mV
     * value. Leave voltage and layout at their compiled defaults. */
    uint32_t zero = read32(record);
    uint32_t a    = read32(record + 0x04);
    uint32_t b    = read32(record + 0x0C);
    if (zero >= 20000U || zero >= a || a >= b || b > 64U * WM_ADC_FULL_SCALE)
    {
        return false;
    }

    /* No CRC. Check the original load acceptance windows and the two
     * redundant upper-segment fields written at 0x0800D672. The intercept
     * is stored modulo 2^32 and can represent a negative number. */
    uint32_t low  = factory_estimate_ma(a - zero);
    uint32_t high = factory_estimate_ma(b - zero);
    if (low <= 4000U || low >= 6500U || high <= 8000U || high >= 12000U || read32(record + 0x1C) != b - a ||
        read32(record + 0x24) != 5000U - a * 5000U / (b - a))
    {
        return false;
    }

    /* Q12.4 is 16 times the mean, so round each absolute sum / 4 once. */
    *settings = board_defaults;
    /* The factory fixture did not measure fast streams. Let the receiver
     * use this unit's factory current curve until it gets matching points. */
    settings->fast[WM_CURRENT]    = (wm_fast_cal_t){0};
    settings->channel[WM_CURRENT] = (wm_channel_cal_t){.has_zero = true,
                                                       .zero_q4  = (zero + 2U) / 4U,
                                                       .a        = {.value = 5000U, .adc_q4 = (a + 2U) / 4U},
                                                       .b        = {.value = 10000U, .adc_q4 = (b + 2U) / 4U}};
    return wm_curves_prepare(NULL, settings);
}

static uint32_t factory_estimate_ma(uint32_t delta)
{
    /* Match integer truncation in the 5 A and 10 A factory fixture checks. */
    return ((delta * 9375U / 130U) * 25U) >> 11;
}

static wm_store_result_t repair(wm_store_t* store, uint32_t source)
{
    uint32_t target = source == MAIN_PAGE ? BACKUP_PAGE : MAIN_PAGE;
    if (!write_verified(target, wm_settings_flash_page(source)))
    {
        return write_failed(store);
    }
    select_pages(store);
    return store->health;
}

static wm_store_result_t write_failed(wm_store_t* store)
{
    /* A write can fail after the CRC reaches flash. Reflect the newest
     * recoverable settings now, without a second automatic repair attempt. */
    select_pages(store);
    return store->health == WM_STORE_DEGRADED ? WM_STORE_DEGRADED : WM_STORE_IO_ERROR;
}

static bool write_verified(uint32_t target, const uint8_t* page)
{
    wm_settings_t check;
    if (!wm_settings_flash_write(target, page))
    {
        return false;
    }
    const uint8_t* actual = wm_settings_flash_page(target);
    return memcmp(actual, page, WM_SETTINGS_PAGE_SIZE) == 0 && decode(actual, &check) == WM_PAGE_VALID;
}

// -----------------------------------------------------------------------------
// Explicit little-endian codec
// -----------------------------------------------------------------------------

static void encode(const wm_settings_t* settings, uint32_t generation)
{
    /* Start from an erased page. The offsets below are part of the saved
     * format, so changing how the compiler lays out a RAM struct will
     * not move a field in flash. Unused bytes stay at 0xff. */
    memset(image, 0xFF, sizeof(image));
    write32(image, SETTINGS_MAGIC);
    write32(image + 4, SETTINGS_VERSION);
    write32(image + 8, generation);
    image[12] = settings->font_policy;
    /* Byte 13 keeps track of measured zeros. The meter uses bits 0 and 1
     * for current and voltage, fast scans use bits 2 and 3 in the same
     * order, and bit 4 records whether both ADCs were used. */
    image[13] = settings->fast_dual ? FAST_DUAL_FLAG : 0;
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        const wm_channel_cal_t* channel = &settings->channel[i];
        image[13] |= (unsigned)channel->has_zero << i;
        write16(image + 0x10 + 4 * i, channel->zero_q4);
        uint8_t* points = image + 0x18 + 16 * i;
        write32(points, channel->a.value);
        write16(points + 4, channel->a.adc_q4);
        write32(points + 8, channel->b.value);
        write16(points + 12, channel->b.adc_q4);

        const wm_fast_cal_t* fast   = &settings->fast[i];
        uint8_t*             stream = image + FAST_OFFSET + FAST_STRIDE * i;
        /* Each channel gets 20 bytes. The first four hold the two zero
         * readings. A and B each use eight more for a shared reference
         * (four bytes) and one ADC count per rate (two bytes each). */
        image[13] |= (unsigned)fast->has_zero << (FAST_ZERO_BIT + i);
        write32(stream + 4, fast->a.value);
        write32(stream + 12, fast->b.value);
        for (unsigned j = 0; j < 2; ++j)
        {
            write16(stream + 2 * j, fast->zero_q4[j]);
            write16(stream + 8 + 2 * j, fast->a.adc_q4[j]);
            write16(stream + 16 + 2 * j, fast->b.adc_q4[j]);
        }
    }
    write32(image + CRC_OFFSET, wm_store_crc32(image, CRC_OFFSET));
}

static wm_page_state_t decode(const uint8_t* page, wm_settings_t* settings)
{
    if (erased(page, WM_SETTINGS_PAGE_SIZE))
    {
        return WM_PAGE_ERASED;
    }
    if (read32(page) != SETTINGS_MAGIC || read32(page + CRC_OFFSET) != wm_store_crc32(page, CRC_OFFSET))
    {
        return WM_PAGE_INVALID;
    }
    uint32_t version = read32(page + 4);
    if (version > SETTINGS_VERSION)
    {
        return WM_PAGE_NEWER;
    }
    /* A v1 page only has the first two flags (mask 3) and ends before
     * the fast records. A v2 page can use all five flags (mask 31).
     * Reject unexpected flags or data in reserved space. Boot repair
     * copies a valid v1 page unchanged until the user explicitly saves. */
    unsigned end = version == 1 ? FAST_OFFSET : V2_END;
    if (!version || (page[13] & ~(version == 1 ? 3U : 31U)) || !erased(page + 14, 2) ||
        !erased(page + end, CRC_OFFSET - end))
    {
        return WM_PAGE_INVALID;
    }
    settings->font_policy = page[12];
    settings->fast_dual   = (page[13] & FAST_DUAL_FLAG) != 0;
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        const uint8_t* zero   = page + 0x10 + 4 * i;
        const uint8_t* points = page + 0x18 + 16 * i;
        if (!erased(zero + 2, 2) || !erased(points + 6, 2) || !erased(points + 14, 2))
        {
            return WM_PAGE_INVALID;
        }
        wm_channel_cal_t* channel = &settings->channel[i];
        channel->has_zero         = (page[13] & (1U << i)) != 0;
        channel->zero_q4          = read16(zero);
        channel->a                = (wm_reference_t){read32(points), read16(points + 4)};
        channel->b                = (wm_reference_t){read32(points + 8), read16(points + 12)};

        wm_fast_cal_t* fast = &settings->fast[i];
        if (version == 1)
        {
            *fast = (wm_fast_cal_t){0};
            continue;
        }
        const uint8_t* stream = page + FAST_OFFSET + FAST_STRIDE * i;
        fast->has_zero        = (page[13] & (1U << (FAST_ZERO_BIT + i))) != 0;
        fast->a.value         = read32(stream + 4);
        fast->b.value         = read32(stream + 12);
        for (unsigned j = 0; j < 2; ++j)
        {
            fast->zero_q4[j]  = read16(stream + 2 * j);
            fast->a.adc_q4[j] = read16(stream + 8 + 2 * j);
            fast->b.adc_q4[j] = read16(stream + 16 + 2 * j);
        }
    }
    return wm_curves_prepare(NULL, settings) ? WM_PAGE_VALID : WM_PAGE_INVALID;
}

// -----------------------------------------------------------------------------
// Byte operations
// -----------------------------------------------------------------------------

uint32_t wm_store_crc32(const uint8_t* bytes, size_t size)
{
    /* CRC-32/ISO-HDLC. Table-free and foreground only. */
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i)
    {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
        {
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320U : 0U);
        }
    }
    return ~crc;
}

static bool erased(const uint8_t* bytes, size_t size)
{
    for (size_t i = 0; i < size; ++i)
    {
        if (bytes[i] != UINT8_MAX)
        {
            return false;
        }
    }
    return true;
}

static uint16_t read16(const uint8_t* p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read32(const uint8_t* p)
{
    return read16(p) | ((uint32_t)read16(p + 2) << 16);
}

static void write16(uint8_t* p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void write32(uint8_t* p, uint32_t value)
{
    write16(p, (uint16_t)value);
    write16(p + 2, (uint16_t)(value >> 16));
}
