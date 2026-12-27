#ifndef WM150_CLI_H
#define WM150_CLI_H

/* USB CDC starts at boot. Only the foreground meter loop services commands. */
#include <stdbool.h>

void cli_init(void);
void cli_process(void);

/* Can be checked with interrupts masked before accepting a finished capture. */
bool cli_session_changed(void);

/* Terminal handoff. Abandon unread input and unsent interactive text. The
 * stream owner must service CDC sessions, OUT discards and IN separately. */
void cli_detach(void);

#endif /* WM150_CLI_H */
