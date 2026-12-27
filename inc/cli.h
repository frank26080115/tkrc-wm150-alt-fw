#ifndef WM150_CLI_H
#define WM150_CLI_H

/* USB CDC starts at boot. Only the foreground meter loop services commands. */
void cli_init(void);
void cli_process(void);

#endif /* WM150_CLI_H */
