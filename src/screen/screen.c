/*
 * The meter takes readings faster than the LCD can draw them. This file decides when the
 * numbers and plots need refreshing and asks display_frame.c to draw the next row. Two buffers
 * let the processor prepare one row while the other travels to the display. If an update falls
 * behind, the next frame uses the latest readings instead of drawing every missed frame.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "screen/screen.h"

#include "screen/display_frame.h"
#include "screen/display_text.h"
#include "screen/lcd.h"

#include <string.h>

#define ANIMATION_MS 100U
#define NUMBERS_MS   200U

/* Up to six labels, two plots and a power fill strip per frame.
 * count is zero when there is nothing to send. Otherwise index selects
 * a rectangle and row counts how many rows we have handed to the LCD.
 * open stays true until the last bits have actually left the SPI port. */
typedef struct
{
    display_rect_t rects[9];
    unsigned       count, index, row;
    bool           open, retry, pulse_patch;
} transfer_t;

/* These flags can overlap. valid means we have a previous frame to
 * compare against. pending means another frame is due. full means
 * redraw everything because the old picture cannot be trusted. fast
 * selects the static PC screen instead of the live meter. */
typedef struct
{
    uint32_t       animation_ms, numbers_ms;
    bool           valid, pending, full, fast;
    screen_stats_t stats;
} schedule_t;

// -----------------------------------------------------------------------------
// State and function prototypes
// -----------------------------------------------------------------------------

static schedule_t      schedule;
static display_frame_t frame;
static transfer_t      tx;
static uint16_t        rows[2][DISPLAY_WIDTH];

_Static_assert(sizeof rows[0] >= sizeof frame.trace[0], "One previous plot per idle row");

static void check_deadline(uint32_t now);
static void queue_frame(const wm_runtime_snapshot_t* snapshot);
static void queue_changes(const display_fields_t* previous);
static void queue_reading(unsigned y, const display_reading_t* old, const display_reading_t* next);
static void queue_pulse(void);
static void queue_rect(unsigned x, unsigned y, unsigned width, unsigned height);
static void send_next_row(void);
static void prepare_row(const display_rect_t* rect);
static bool cancel_meter(void);

// -----------------------------------------------------------------------------
// Public scheduling and handoff
// -----------------------------------------------------------------------------

void screen_meter(bool first)
{
    wm_runtime_snapshot_t snapshot;
    runtime_snapshot(&snapshot);
    if (first)
    {
        schedule                = (schedule_t){.animation_ms = snapshot.now_ms, .pending = true, .full = true};
        tx                      = (transfer_t){0};
        frame.limit[WM_VOLTAGE] = frame.limit[WM_CURRENT] = 0;
        frame.totals_cycle_ms                             = snapshot.now_ms;
    }
    check_deadline(snapshot.now_ms);

    if (tx.pulse_patch)
    {
        /* Finish the footer patch even if a layout or curve changed too. */
        send_next_row();
        return;
    }

    bool pwm_off = !snapshot.pwm.active;
    /* Refresh just the PWM label first if the servo starts or stops. A complete
     * redraw may take several passes, and the old pulse width would be misleading
     * until we reached the bottom of the screen. */
    if (schedule.valid && pwm_off != frame.fields.pwm_off)
    {
        if (!cancel_meter())
        {
            return;
        }
        frame.fields.pwm_off = pwm_off;
        display_pulse(frame.fields.pulse, snapshot.pwm.width_us, pwm_off);
        tx.pulse_patch = true;
        queue_pulse();
    }
    else if (schedule.valid &&
             (snapshot.large != frame.fields.large || snapshot.meter.revision != frame.fields.revision))
    {
        /* A font change moves the divider. A new calibration can move
         * every point on both plots. Rebuild the whole screen once the
         * LCD has finished the row it is already sending. */
        if (!cancel_meter())
        {
            return;
        }
        schedule.full = schedule.pending = true;
    }

    if (!tx.count && schedule.pending)
    {
        queue_frame(&snapshot);
    }
    if (tx.count)
    {
        send_next_row();
    }
}

/* Call repeatedly when leaving the live meter. Drop any meter rows that have not
 * started yet, but let the current transfer finish. Once screen_fast() queues the
 * static message, keep sending its rows until the whole message is done. */
bool screen_idle(void)
{
    if (!schedule.fast)
    {
        return cancel_meter();
    }
    if (tx.count)
    {
        send_next_row();
    }
    return !tx.count;
}

void screen_fast(void)
{
    /* The caller has drained all meter transfers and latched fast mode. */
    schedule.fast = true;
    queue_rect(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT);
}

screen_stats_t screen_stats(void)
{
    return schedule.stats;
}

// -----------------------------------------------------------------------------
// Frame and damage tracking
// -----------------------------------------------------------------------------

static void check_deadline(uint32_t now)
{
    uint32_t elapsed = now - schedule.animation_ms;
    if (elapsed >= ANIMATION_MS)
    {
        /* Only one frame can be pending. If three deadlines passed while we were
         * busy, request the newest frame once and count the updates we skipped. */
        uint32_t due = elapsed / ANIMATION_MS;
        schedule.animation_ms += due * ANIMATION_MS;
        schedule.stats.missed += (tx.count || schedule.pending) ? due : due - 1U;
        schedule.pending = true;
    }
}

static void queue_frame(const wm_runtime_snapshot_t* snapshot)
{
    display_fields_t previous = frame.fields;
    bool             numbers  = !schedule.valid || snapshot->now_ms - schedule.numbers_ms >= NUMBERS_MS;
    /* display_prepare() will replace both plots in frame. While DMA is
     * idle we can borrow the two pixel buffers for the old plots, one
     * per channel. queue_changes() compares them before send_next_row()
     * reuses the buffers for pixels. A full redraw needs no comparison. */
    if (!schedule.full)
    {
        for (unsigned ch = 0; ch < WM_CHANNEL_COUNT; ++ch)
        {
            memcpy(rows[ch], frame.trace[ch], sizeof frame.trace[ch]);
        }
    }
    /* Sampling continued while we copied the plot. If some of the history was
     * overwritten, discard this attempt before sending any of it to the LCD. */
    if (!display_prepare(&frame, snapshot, numbers))
    {
        ++schedule.stats.invalidated;
        schedule.full = true;
        return; /* Retry from the current cursor on the next poll. */
    }
    if (numbers)
    {
        schedule.numbers_ms = snapshot->now_ms;
        ++schedule.stats.number_updates;
    }
    if (schedule.full)
    {
        queue_rect(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT);
    }
    else
    {
        queue_changes(&previous);
    }
    schedule.valid   = true;
    schedule.pending = schedule.full = false;
    ++schedule.stats.frames;
}

static void queue_changes(const display_fields_t* previous)
{
    const display_fields_t* f = &frame.fields;
    unsigned                d = display_divider(f->large);
    if (strcmp(previous->pulse, f->pulse))
    {
        queue_pulse();
    }
    queue_reading(0, &previous->voltage, &f->voltage);
    queue_reading(101, &previous->current, &f->current);
    if (strcmp(previous->power, f->power))
    {
        queue_rect(35, POWER_TEXT_TOP, 50, POWER_TEXT_HEIGHT);
    }
    if (strcmp(previous->capacity, f->capacity))
    {
        queue_rect(2, 229, 104, 8);
    }
    if (strcmp(previous->elapsed, f->elapsed))
    {
        queue_rect(120, 229, 80, 8);
    }
    /* Only redraw the strip between the old and new ends of the bar. Growing
     * paints it in color and shrinking paints it black. */
    if (previous->bar != f->bar)
    {
        unsigned left  = previous->bar < f->bar ? previous->bar : f->bar;
        unsigned right = previous->bar + f->bar - left;
        queue_rect(121 + left, POWER_BAR_TOP, right - left, POWER_BAR_HEIGHT);
    }
    unsigned plot_bytes = (319U - d) * sizeof(display_column_t);
    if (memcmp(rows[WM_VOLTAGE], frame.trace[WM_VOLTAGE], plot_bytes))
    {
        queue_rect(d + 1, PLOT_TOP_MARGIN, 319 - d, PLOT_HEIGHT);
    }
    if (memcmp(rows[WM_CURRENT], frame.trace[WM_CURRENT], plot_bytes))
    {
        queue_rect(d + 1, 101 + PLOT_TOP_MARGIN, 319 - d, PLOT_HEIGHT);
    }
}

static void queue_reading(unsigned y, const display_reading_t* old, const display_reading_t* next)
{
    if (!strcmp(old->text, next->text))
    {
        return;
    }
    /* A layout change always gets a full redraw. Otherwise leave stationary
     * units on the LCD, including across the 99.9 A to 100 A transition. */
    bool unit_changed = strcmp(old->text + old->count, next->text + next->count) != 0;
    if (frame.fields.large)
    {
        unsigned top = unit_changed ? 6U : 26U;
        queue_rect(4, y + top, 192, 74U - top);
    }
    else
    {
        queue_rect(4, y + 44, 48, unit_changed ? 28 : 12);
    }
}

static void queue_pulse(void)
{
    queue_rect(262, 229, 56, 8); /* All seven UNSCII cells, including PWM OFF. */
}

static void queue_rect(unsigned x, unsigned y, unsigned width, unsigned height)
{
    tx.rects[tx.count++] = (display_rect_t){x, y, width, height};
}

// -----------------------------------------------------------------------------
// One in-flight DMA row and one prepared row
// -----------------------------------------------------------------------------

/* Each call can start at most one row. On entry tx.open is false for
 * a new rectangle. Otherwise the last row sent may still be in flight
 * and tx.row already points at the next prepared row. Once tx.row equals
 * the height, only closing the LCD transfer remains. */
static void send_next_row(void)
{
    const display_rect_t* rect = &tx.rects[tx.index];
    if (!tx.open)
    {
        lcd_begin_rect(rect->x, rect->y, rect->width, rect->height);
        tx.open = true;
        tx.row  = 0;
        prepare_row(rect);
    }
    else if (!lcd_row_done())
    {
        return;
    }

    if (!lcd_transfer_failed() && tx.row < rect->height)
    {
        /* Even and odd rows have separate buffers. Once DMA starts reading this
         * row, advance to the other buffer and draw the next row while the current
         * one is still being sent. */
        lcd_send_row(rows[tx.row & 1U] + rect->x, rect->width);
        if (++tx.row < rect->height)
        {
            prepare_row(rect);
        }
        return;
    }

    if (!lcd_end_rect())
    {
        return;
    }
    tx.open = false;
    if (lcd_transfer_failed())
    {
        ++schedule.stats.transfer_errors;
        if (!tx.retry)
        {
            /* tx.open is now false. Keep the rectangle index unchanged
             * so the next call opens the same window and starts at row 0. */
            tx.retry = true;
            return;
        }
        /* A failed panel must not hold the fast ADC transition forever.
         * In meter mode rebuild from live data at the next deadline. */
        tx.retry = tx.pulse_patch = false;
        tx.index = tx.count = 0;
        schedule.full       = true;
        return;
    }
    tx.retry = tx.pulse_patch = false;
    if (++tx.index == tx.count)
    {
        tx.index = tx.count = 0;
    }
}

static void prepare_row(const display_rect_t* rect)
{
    uint16_t* pixels = rows[tx.row & 1U];
    if (schedule.fast)
    {
        display_fast_row(tx.row, pixels);
    }
    else
    {
        display_meter_row(&frame, rect, tx.row, pixels);
    }
}

static bool cancel_meter(void)
{
    if (tx.open && !lcd_end_rect())
    {
        return false;
    }
    if (tx.count)
    {
        tx.open = tx.retry = tx.pulse_patch = false;
        tx.index = tx.count = 0;
        /* After a storage pause or priority patch, some of the old frame
         * may be visible. The next snapshot restores the whole layout. */
        schedule.full = schedule.pending = true;
    }
    return true;
}
