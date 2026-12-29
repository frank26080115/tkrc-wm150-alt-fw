#ifndef WM150_CLI_H
#define WM150_CLI_H

/* USB CDC starts at boot. Only the foreground meter loop services commands. */
#include <stdbool.h>

void cli_init(void);
void cli_process(void);

/* Can be checked with interrupts masked before accepting a finished capture. */
bool cli_session_changed(void);

/* Terminal handoff. Abandon all input immediately. The stream owner drains
 * ordered output through the entry acknowledgement and takes over CDC. */
void cli_detach(void);

#endif /* WM150_CLI_H */
