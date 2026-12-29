/* Mirrored WM150 settings. Call only from foreground with acquisition paused. */
#ifndef WM150_SETTINGS_STORE_H
#define WM150_SETTINGS_STORE_H

#include "meter_types.h"

typedef enum
{
    WM_PAGE_ERASED,
    WM_PAGE_INVALID,
    WM_PAGE_VALID,
    WM_PAGE_NEWER
} wm_page_state_t;

typedef enum
{
    WM_STORE_OK,        /* Verified mirrors or clean blank startup. */
    WM_STORE_CORRUPT,   /* No usable page. Defaults remain available. */
    WM_STORE_CONFLICT,  /* Ambiguous generation. Prefer main and preserve both. */
    WM_STORE_NEWER,     /* Unsupported newer schema. Preserve both. */
    WM_STORE_DEGRADED,  /* One usable copy or mismatched generations. */
    WM_STORE_IO_ERROR,  /* Flash operation failed. Check both page states. */
    WM_STORE_INVALID,   /* Invalid candidate. No change to storage. */
    WM_STORE_DESTROYED, /* Explicit reset succeeded. Saves disabled until boot. */
    WM_STORE_BUSY       /* The session cannot start a storage operation yet. */
} wm_store_result_t;

typedef struct
{
    wm_settings_t     committed; /* Baseline for edits, cancel and explicit saves. */
    uint32_t          generation;
    wm_page_state_t   main;
    wm_page_state_t   backup;
    wm_page_state_t   boot_main; /* Before boot repair, for diagnostics. */
    wm_page_state_t   boot_backup;
    wm_store_result_t health;
    bool              has_record;
    bool              factory_current; /* No saved record and current came from page 13. */
    bool              destroyed;
} wm_store_t;

/* Boot once per reset. All outcomes supply usable RAM settings. */
wm_store_result_t wm_store_boot(wm_store_t* store);

/* Check committed even on failure. A new backup may already be durable. */
wm_store_result_t wm_store_save(wm_store_t* store, const wm_settings_t* candidate);

/* Explicit operator reset only. A successful erase returns WM_STORE_OK. */
wm_store_result_t wm_store_destroy(wm_store_t* store);

uint32_t wm_store_crc32(const uint8_t* bytes, size_t size);

#endif /* WM150_SETTINGS_STORE_H */
