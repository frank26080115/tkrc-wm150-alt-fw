#ifndef WM150_CLI_H
#define WM150_CLI_H

/* USB serial console. Service it from foreground code, including long waits. */
void cli_init(void);
void cli_process(void);

#endif /* WM150_CLI_H */
