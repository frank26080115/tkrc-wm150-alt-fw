#ifndef WM150_SETTINGS_FLASH_H
#define WM150_SETTINGS_FLASH_H

/* Page operations for the two application settings mirrors. */
#include <stdbool.h>
#include <stdint.h>

#define WM_SETTINGS_PAGE_SIZE       1024U
#define WM_SETTINGS_MAIN_ADDRESS     0x0801F800UL
#define WM_SETTINGS_BACKUP_ADDRESS   0x0801FC00UL

/* Returns a read-only flash view, or NULL for any other address. */
const uint8_t *wm_settings_flash_page(uint32_t address);

/* Separate read-only view of the 60-byte stock calibration record. Only
 * completed records matching this MCU are returned. Check the points next. */
const uint8_t *wm_settings_factory_record(void);

/* Call with acquisition paused. Write replaces a whole page and verifies it.
 * The source must remain readable throughout the erase and programming. */
bool wm_settings_flash_write(uint32_t address, const uint8_t *page);
bool wm_settings_flash_erase(uint32_t address);

#endif /* WM150_SETTINGS_FLASH_H */
