/*
 * When bootloader sounds are enabled, a short beep signals events such as the start or
 * completion of an upload. This file remembers pending requests and checks the elapsed time
 * each time the loader calls beep_poll. That lets the USB connection keep responding while the
 * buzzer is sounding.
 */
#include "beep.h"

#if WM_BOOT_BEEPS
#include "board.h"

#define BEEP_MS 200U
#define GAP_MS   50U

/* USB owns requested, foreground owns started. Keep up to two waiting
 * events so even a short upload can finish during the entry beep. */
static volatile unsigned requested, started;
static uint16_t changed;
static enum { IDLE, PLAYING, GAP } state;

void beep_init(void)
{
    board_beep_init();
    requested = started = 0;
    state = IDLE;
    beep_request();
    beep_poll();
}

void beep_request(void)
{
    if (requested - started < 2U)
    {
        ++requested;
    }
}

int beep_poll(void)
{
    uint16_t now = board_beep_ticks();
    uint16_t elapsed = now - changed;
    if (state == PLAYING)
    {
        if (elapsed < BEEP_MS * BOOT_TICKS_PER_MS)
        {
            return 1;
        }
        board_beep_output(0);
        state = GAP;
        changed = now;
        elapsed = 0;
    }
    if (state == GAP && elapsed >= GAP_MS * BOOT_TICKS_PER_MS)
    {
        state = IDLE;
    }
    /* The gap only separates two beeps. If nothing else is queued, let the
     * bootloader reset as soon as the last tone ends. */
    if (requested == started)
    {
        return 0;
    }
    if (state == IDLE)
    {
        ++started;
        board_beep_output(1);
        state = PLAYING;
        changed = now;
    }
    return 1;
}

void beep_shutdown(void)
{
    board_beep_shutdown();
}
#endif
