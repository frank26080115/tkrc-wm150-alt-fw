#ifndef WM150_SCREEN_H
#define WM150_SCREEN_H

/* Foreground LCD owner. One meter poll submits at most one DMA row. */
#include <stdbool.h>
#include <stdint.h>

typedef struct
{
    uint32_t frames, number_updates, missed, invalidated, transfer_errors;
} screen_stats_t;

void           screen_meter(bool first);
screen_stats_t screen_stats(void);

/* Call repeatedly for handoff. Abandon pending meter work and drain the
 * active row. After screen_fast(), finish the static screen before returning
 * true. The runtime stops calling the screen after entering acquisition. */
bool screen_idle(void);
void screen_fast(void);

#endif /* WM150_SCREEN_H */
