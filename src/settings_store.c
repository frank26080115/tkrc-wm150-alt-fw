/* Boot selection, repair and explicit saves of the WM150 settings mirrors. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "settings_store.h"

#include "meter_curve.h"
#include "middle/settings_flash.h"
#include <string.h>

// -----------------------------------------------------------------------------
// Version 1 byte layout
// -----------------------------------------------------------------------------

#define SETTINGS_MAGIC    0x35314D57U
#define SETTINGS_VERSION  1U
#define CRC_OFFSET        0x3FCU
#define MAIN_PAGE         WM_SETTINGS_MAIN_ADDRESS
#define BACKUP_PAGE       WM_SETTINGS_BACKUP_ADDRESS

_Static_assert(CRC_OFFSET + 4 == WM_SETTINGS_PAGE_SIZE, "Settings CRC must be last");
_Static_assert(WM_CURRENT == 0 && WM_VOLTAGE == 1 && WM_CHANNEL_COUNT == 2,
               "Channel order determines flash offsets and zero flags");

/* One foreground writer. Keep the page off the interruptible call stack. */
static uint8_t image[WM_SETTINGS_PAGE_SIZE];

/* First-board, five-channel captures. See docs/bench-measurements.md.
 * Use the unloaded current offset at the same input voltage as the load
 * tests. ADC coordinates are absolute counts multiplied by 16. */
static const wm_settings_t board_defaults = {
    .channel = {
        [WM_CURRENT] = {
            .has_zero = true, .zero_q4 = 1597U,
            .a = {.value = 1000U, .adc_q4 = 1882U},
            .b = {.value = 5000U, .adc_q4 = 3017U},
        },
        [WM_VOLTAGE] = {
            .has_zero = true, .zero_q4 = 294U,
            .a = {.value = 24182U, .adc_q4 = 29885U},
        },
    },
    .font_policy = WM_FONT_SMALL
};

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static uint32_t select_pages(wm_store_t *store);
static bool import_factory_current(wm_settings_t *settings);
static uint32_t factory_estimate_ma(uint32_t delta);
static wm_store_result_t repair(wm_store_t *store, uint32_t source);
static wm_store_result_t write_failed(wm_store_t *store);
static bool write_verified(uint32_t target, const uint8_t *page);
static void encode(const wm_settings_t *settings, uint32_t generation);
static wm_page_state_t decode(const uint8_t *page, wm_settings_t *settings);
static bool erased(const uint8_t *bytes, size_t size);
static uint16_t read16(const uint8_t *p);
static uint32_t read32(const uint8_t *p);
static void write16(uint8_t *p, uint16_t value);
static void write32(uint8_t *p, uint32_t value);

// -----------------------------------------------------------------------------
// Public operations
// -----------------------------------------------------------------------------

wm_store_result_t wm_store_boot(wm_store_t *store)
{
    *store = (wm_store_t){0};
    uint32_t source = select_pages(store);
    store->boot_main = store->main;
    store->boot_backup = store->backup;
    if (store->health == WM_STORE_DEGRADED)
    {
        return repair(store, source);
    }
    return store->health;
}

wm_store_result_t wm_store_save(wm_store_t *store, const wm_settings_t *candidate)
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
    uint32_t source = select_pages(store);
    if (store->health == WM_STORE_NEWER || store->health == WM_STORE_CONFLICT)
    {
        return store->health;
    }
    if (source)
    {
        encode(&requested, store->generation);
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
    if (!write_verified(BACKUP_PAGE, image) || !write_verified(MAIN_PAGE, image))
    {
        return write_failed(store);
    }
    select_pages(store);
    return store->health;
}

wm_store_result_t wm_store_destroy(wm_store_t *store)
{
    /* Attempt both erases. A surviving page remains recoverable on reboot. */
    bool backup_ok = wm_settings_flash_erase(BACKUP_PAGE);
    bool main_ok = wm_settings_flash_erase(MAIN_PAGE);
    select_pages(store);
    if (store->main != WM_PAGE_ERASED || store->backup != WM_PAGE_ERASED)
    {
        return WM_STORE_IO_ERROR;
    }
    store->destroyed = true;
    store->health = WM_STORE_DESTROYED;
    return main_ok && backup_ok ? WM_STORE_OK : WM_STORE_IO_ERROR;
}

// -----------------------------------------------------------------------------
// Mirror selection and verification
// -----------------------------------------------------------------------------

/* Return the chosen mirror address, or zero for a RAM-only fallback.
 * Keep physical page status separate from the chosen RAM values. */
static uint32_t select_pages(wm_store_t *store)
{
    const uint8_t *main = wm_settings_flash_page(MAIN_PAGE);
    const uint8_t *backup = wm_settings_flash_page(BACKUP_PAGE);
    wm_settings_t a, b;
    store->health = WM_STORE_OK;
    store->main = decode(main, &a);
    store->backup = decode(backup, &b);
    bool main_valid = store->main == WM_PAGE_VALID;
    bool backup_valid = store->backup == WM_PAGE_VALID;
    bool use_backup = !main_valid && backup_valid;
    store->has_record = main_valid || backup_valid;
    store->factory_current = false;

    if (store->main == WM_PAGE_NEWER || store->backup == WM_PAGE_NEWER)
    {
        store->health = WM_STORE_NEWER;
    }
    else if (!store->has_record)
    {
        store->health = (store->main == WM_PAGE_ERASED && store->backup == WM_PAGE_ERASED)
                      ? WM_STORE_OK : WM_STORE_CORRUPT;
    }
    else if (!main_valid || !backup_valid)
    {
        store->health = WM_STORE_DEGRADED;
    }
    else if (memcmp(main, backup, WM_SETTINGS_PAGE_SIZE) != 0)
    {
        uint32_t delta = read32(backup + 8) - read32(main + 8);
        if (delta == 0 || delta == 0x80000000U)
        {
            store->health = WM_STORE_CONFLICT;
        }
        else
        {
            use_backup = delta < 0x80000000U;
            store->health = WM_STORE_DEGRADED;
        }
    }
    if (!store->has_record)
    {
        store->committed = board_defaults;
        store->factory_current = import_factory_current(&store->committed);
        store->generation = 0;
        return 0;
    }
    store->committed = use_backup ? b : a;
    store->generation = read32((use_backup ? backup : main) + 8);
    return use_backup ? BACKUP_PAGE : MAIN_PAGE;
}

static bool import_factory_current(wm_settings_t *settings)
{
    const uint8_t *record = wm_settings_factory_record();
    if (!record)
    {
        return false;
    }

    /* Each point is a trimmed mean of 64-sample sums. The stock firmware
     * also recorded voltage during the 5 A step, without a reference mV
     * value. Leave voltage and layout at their compiled defaults. */
    uint32_t zero = read32(record);
    uint32_t a = read32(record + 0x04);
    uint32_t b = read32(record + 0x0C);
    if (zero >= 20000U || zero >= a || a >= b || b > 64U * WM_ADC_FULL_SCALE)
    {
        return false;
    }

    /* No CRC. Check the original load acceptance windows and the two
     * redundant upper-segment fields written at 0x0800D672. The intercept
     * is stored modulo 2^32 and can represent a negative number. */
    uint32_t low = factory_estimate_ma(a - zero);
    uint32_t high = factory_estimate_ma(b - zero);
    if (low <= 4000U || low >= 6500U || high <= 8000U || high >= 12000U ||
        read32(record + 0x1C) != b - a ||
        read32(record + 0x24) != 5000U - a * 5000U / (b - a))
    {
        return false;
    }

    /* Q12.4 is 16 times the mean, so round each absolute sum / 4 once. */
    wm_settings_t candidate = *settings;
    candidate.channel[WM_CURRENT] = (wm_channel_cal_t){
        .has_zero = true, .zero_q4 = (zero + 2U) / 4U,
        .a = {.value = 5000U, .adc_q4 = (a + 2U) / 4U},
        .b = {.value = 10000U, .adc_q4 = (b + 2U) / 4U}
    };
    if (!wm_curves_prepare(NULL, &candidate))
    {
        return false;
    }
    *settings = candidate;
    return true;
}

static uint32_t factory_estimate_ma(uint32_t delta)
{
    /* Match integer truncation in the 5 A and 10 A factory fixture checks. */
    return ((delta * 9375U / 130U) * 25U) >> 11;
}

static wm_store_result_t repair(wm_store_t *store, uint32_t source)
{
    uint32_t target = source == MAIN_PAGE ? BACKUP_PAGE : MAIN_PAGE;
    if (!write_verified(target, wm_settings_flash_page(source)))
    {
        return write_failed(store);
    }
    select_pages(store);
    return store->health;
}

static wm_store_result_t write_failed(wm_store_t *store)
{
    /* A write can fail after the CRC reaches flash. Reflect the newest
     * recoverable settings now, without a second automatic repair attempt. */
    select_pages(store);
    return store->health == WM_STORE_DEGRADED ? WM_STORE_DEGRADED : WM_STORE_IO_ERROR;
}

static bool write_verified(uint32_t target, const uint8_t *page)
{
    wm_settings_t check;
    if (!wm_settings_flash_write(target, page))
    {
        return false;
    }
    const uint8_t *actual = wm_settings_flash_page(target);
    return memcmp(actual, page, WM_SETTINGS_PAGE_SIZE) == 0 &&
           decode(actual, &check) == WM_PAGE_VALID;
}

// -----------------------------------------------------------------------------
// Explicit little-endian codec
// -----------------------------------------------------------------------------

static void encode(const wm_settings_t *settings, uint32_t generation)
{
    memset(image, 0xFF, sizeof(image));
    write32(image, SETTINGS_MAGIC);
    write32(image + 4, SETTINGS_VERSION);
    write32(image + 8, generation);
    image[12] = settings->font_policy;
    image[13] = 0;
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        const wm_channel_cal_t *channel = &settings->channel[i];
        image[13] |= (unsigned)channel->has_zero << i;
        write16(image + 0x10 + 4 * i, channel->zero_q4);
        uint8_t *points = image + 0x18 + 16 * i;
        write32(points, channel->a.value);
        write16(points + 4, channel->a.adc_q4);
        write32(points + 8, channel->b.value);
        write16(points + 12, channel->b.adc_q4);
    }
    write32(image + CRC_OFFSET, wm_store_crc32(image, CRC_OFFSET));
}

static wm_page_state_t decode(const uint8_t *page, wm_settings_t *settings)
{
    if (erased(page, WM_SETTINGS_PAGE_SIZE))
    {
        return WM_PAGE_ERASED;
    }
    if (read32(page) != SETTINGS_MAGIC ||
        read32(page + CRC_OFFSET) != wm_store_crc32(page, CRC_OFFSET))
    {
        return WM_PAGE_INVALID;
    }
    if (read32(page + 4) > SETTINGS_VERSION)
    {
        return WM_PAGE_NEWER;
    }
    if (read32(page + 4) != SETTINGS_VERSION || (page[13] & ~3U) ||
        !erased(page + 14, 2) || !erased(page + 0x38, CRC_OFFSET - 0x38))
    {
        return WM_PAGE_INVALID;
    }
    settings->font_policy = page[12];
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        const uint8_t *zero = page + 0x10 + 4 * i;
        const uint8_t *points = page + 0x18 + 16 * i;
        if (!erased(zero + 2, 2) || !erased(points + 6, 2) || !erased(points + 14, 2))
        {
            return WM_PAGE_INVALID;
        }
        wm_channel_cal_t *channel = &settings->channel[i];
        channel->has_zero = (page[13] & (1U << i)) != 0;
        channel->zero_q4 = read16(zero);
        channel->a = (wm_reference_t){read32(points), read16(points + 4)};
        channel->b = (wm_reference_t){read32(points + 8), read16(points + 12)};
    }
    return wm_curves_prepare(NULL, settings) ? WM_PAGE_VALID : WM_PAGE_INVALID;
}

// -----------------------------------------------------------------------------
// Byte operations
// -----------------------------------------------------------------------------

uint32_t wm_store_crc32(const uint8_t *bytes, size_t size)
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

static bool erased(const uint8_t *bytes, size_t size)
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

static uint16_t read16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read32(const uint8_t *p)
{
    return read16(p) | ((uint32_t)read16(p + 2) << 16);
}

static void write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void write32(uint8_t *p, uint32_t value)
{
    write16(p, (uint16_t)value);
    write16(p + 2, (uint16_t)(value >> 16));
}
