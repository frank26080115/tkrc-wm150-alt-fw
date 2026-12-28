#ifndef WM150_DEMO_CLI_H
#define WM150_DEMO_CLI_H

/* USB console and synchronous screen selection for the photo firmware. */
#include <stdbool.h>

void demo_cli_init(void);
void demo_cli_poll(void);
bool demo_show(unsigned index);

#endif /* WM150_DEMO_CLI_H */
