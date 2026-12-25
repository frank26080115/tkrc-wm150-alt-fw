#ifndef WM150_MIDDLE_FLASH_H
#define WM150_MIDDLE_FLASH_H

/* Access to the stock calibration and operating records on their own pages. */
#include "wm_types.h"

void load_operating_config(wm_config_t *config);
bool save_operating_config_if_pending(const wm_config_t *config);
/* False indicates a completely erased calibration page. */
bool load_factory_calibration(wm_calibration_t *cal);
bool save_factory_calibration(const wm_calibration_t *cal);
void read_calibration_id(uint16_t id[4]);

#endif /* WM150_MIDDLE_FLASH_H */
