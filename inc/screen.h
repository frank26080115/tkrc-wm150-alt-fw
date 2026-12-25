#ifndef WM150_SCREEN_H
#define WM150_SCREEN_H

/* Foreground rendering of a measurement snapshot. Redraw on entry and
 * when the startup guard clears, then update only the changing readouts.
 */
#include "wm_types.h"

void draw_measurement_screen(const wm_measurements_t *m);
void update_measurement_screen(const wm_measurements_t *m);

#endif /* WM150_SCREEN_H */
