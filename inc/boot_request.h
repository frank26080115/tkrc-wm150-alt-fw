#ifndef WM150_BOOT_REQUEST_H
#define WM150_BOOT_REQUEST_H

/* One-shot application to HID loader request. Both linker scripts reserve
 * these two words at the start of SRAM, outside startup's data/BSS ranges. */
#include <stdbool.h>
#include <stdint.h>

#define WM_BOOT_MAGIC 0x34444948U  /* "HID4" in little endian */

extern volatile uint32_t wm_boot_request[2];

static inline void wm_set_boot_request(bool requested)
{
    wm_boot_request[1] = requested ? ~WM_BOOT_MAGIC : 0U;
    wm_boot_request[0] = requested ? WM_BOOT_MAGIC : 0U;
}

static inline bool wm_take_boot_request(bool software_reset)
{
    bool requested = software_reset && wm_boot_request[0] == WM_BOOT_MAGIC &&
                     wm_boot_request[1] == ~WM_BOOT_MAGIC;
    /* Clear even on cold boot, a partial write or a failed clock start. */
    wm_set_boot_request(false);
    return requested;
}

#endif /* WM150_BOOT_REQUEST_H */
