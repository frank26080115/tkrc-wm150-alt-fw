#ifndef WM150_CALIBRATION_H
#define WM150_CALIBRATION_H

/* Startup calibration runs before the servo output or sampling tick is enabled. */
#include "wm_types.h"

bool start_sampling_and_load_calibration(wm_calibration_t *cal);

#endif /* WM150_CALIBRATION_H */
