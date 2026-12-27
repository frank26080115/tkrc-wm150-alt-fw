#ifndef WM150_CALIBRATION_H
#define WM150_CALIBRATION_H

/* Startup calibration runs before the servo output or sampling tick is enabled. */
#include "wm_types.h"

/* On a failed load, defer the interactive factory sequence until after splash. */
bool load_meter_calibration(wm_calibration_t *cal);
void service_factory_setup(wm_calibration_t *cal);

#endif /* WM150_CALIBRATION_H */
