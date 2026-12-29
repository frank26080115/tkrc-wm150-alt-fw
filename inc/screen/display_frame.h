#ifndef WM150_DISPLAY_FRAME_H
#define WM150_DISPLAY_FRAME_H

/* Foreground rendering. A prepared frame owns the samples and text that
 * its row transfers need, independent of further DMA and settings changes. */
#include "runtime.h"

#define DISPLAY_COLUMNS 263U
#define DISPLAY_WIDTH   320U
#define DISPLAY_HEIGHT  240U

/* Shared by the full-frame renderer and partial LCD updates. */
#define PLOT_TOP_MARGIN   5U
#define PLOT_HEIGHT       (100U - PLOT_TOP_MARGIN)
#define POWER_TEXT_TOP    208U
#define POWER_TEXT_HEIGHT 12U
#define POWER_BAR_TOP     203U
#define POWER_BAR_HEIGHT  21U

typedef struct
{
    /* Inline labels use the full string. Otherwise the unit starts at count. */
    char    text[8];
    uint8_t x, count, unit_x, unit_count;
} display_reading_t;

typedef struct
{
    display_reading_t voltage, current;
    char              power[6];
    char              capacity[16], elapsed[12], pulse[8];
    bool              large, pwm_off;
    uint8_t           bar, power_x;
    uint32_t          revision;
} display_fields_t;

/* A column changes meaning during frame preparation. First it holds the
 * ADC reading from history. Once the scale is known, project() replaces
 * that reading with the first and last rows to color. Both representations
 * fit in the same two bytes. Only read y after projection. */
typedef union
{
    uint16_t raw;
    struct
    {
        uint8_t top, bottom;
    } y;
} display_column_t;

typedef struct
{
    display_fields_t fields;
    display_column_t trace[WM_CHANNEL_COUNT][DISPLAY_COLUMNS];
    uint32_t         limit[WM_CHANNEL_COUNT];
    uint32_t         totals_cycle_ms;
} display_frame_t;

typedef struct
{
    uint16_t x, y, width, height;
} display_rect_t;

/* On failed history validation retry with a fresh snapshot before sending. */
bool     display_prepare(display_frame_t* frame, const wm_runtime_snapshot_t* snapshot, bool latch_numbers);
unsigned display_divider(bool large);
void     display_meter_row(const display_frame_t* frame,
                           const display_rect_t*  rect,
                           unsigned               offset,
                           uint16_t               pixels[DISPLAY_WIDTH]);
void     display_fast_row(unsigned y, uint16_t pixels[DISPLAY_WIDTH]);

#endif /* WM150_DISPLAY_FRAME_H */
