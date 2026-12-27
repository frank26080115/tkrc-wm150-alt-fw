#ifndef WM150_SCREEN_H
#define WM150_SCREEN_H

/* Foreground LCD owner. Stop submitting new meter work while draining. */
#include <stdbool.h>

bool screen_idle(void);
void screen_meter(bool first);
void screen_fast(void);

#endif /* WM150_SCREEN_H */
