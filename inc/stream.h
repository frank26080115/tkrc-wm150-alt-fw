#ifndef WM150_STREAM_H
#define WM150_STREAM_H

/* Foreground CDC output. The console and acquisition share one ordered
 * transmit queue. Reset its contents only on boot or a USB session change. */
#include "runtime.h"

#define WM_REPLY_SPACE 1024U /* Largest interactive response, including help */

void stream_reset(void);
unsigned stream_space(void);
void stream_put(char c);
bool stream_start(wm_stream_t mode, unsigned period_ms);
bool stream_stop(wm_stream_t mode, uint32_t *dropped);
void stream_poll(void);

/* After terminal entry this also owns USB session and OUT housekeeping. */
void stream_fast_poll(void);

#endif /* WM150_STREAM_H */
