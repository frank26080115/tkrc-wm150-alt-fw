/* Convert one coherent meter snapshot into fixed plot spans and labels.
 * Only the two output rows need RGB565 storage. */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "display_frame.h"

#include "data/lcd_assets.h"
#include "display_text.h"

#include <string.h>

#define WHITE    0xFFFFU
#define YELLOW   0xFFE0U
#define CYAN     0x46FFU
#define MAGENTA  0xF81FU
#define RED      0xF800U

_Static_assert(sizeof(display_column_t) == 2, "Plot storage budget");

static const uint32_t ranges[WM_CHANNEL_COUNT][5] = {
    [WM_CURRENT] = {10000, 20000, 40000, 80000, 160000},
    [WM_VOLTAGE] = {10000, 25000, 50000}
};

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static bool prepare_plots(display_frame_t *frame, const wm_runtime_snapshot_t *snapshot);
static void project(display_column_t *columns, unsigned width, const wm_curve_t *curve,
                    uint32_t limit);
static void draw_band(const display_frame_t *frame, const display_rect_t *rect,
                      unsigned y, uint16_t *pixels);
static void draw_footer(const display_fields_t *f, unsigned y, uint16_t *pixels);
static unsigned power_width(uint32_t mw);

// -----------------------------------------------------------------------------
// Frame preparation and rendering
// -----------------------------------------------------------------------------

bool display_prepare(display_frame_t *frame, const wm_runtime_snapshot_t *snapshot,
                     bool latch_numbers)
{
    if (!prepare_plots(frame, snapshot))
    {
        return false;
    }
    display_fields_t *f = &frame->fields;
    f->large = snapshot->large;
    f->revision = snapshot->meter.revision;
    wm_live_values_t values = wm_live_values(&snapshot->meter);
    f->bar = snapshot->meter.fresh ? power_width(values.power_mw) : 0;
    if (latch_numbers)
    {
        if (snapshot->meter.fresh)
        {
            display_voltage(f->voltage, values.voltage_mv);
            display_current(f->current, values.current_ma);
            display_power(f->power, values.power_mw);
        }
        else
        {
            memcpy(f->voltage, "--.--V", sizeof "--.--V");
            memcpy(f->current, "--.--A", sizeof "--.--A");
            memcpy(f->power, "--W", sizeof "--W");
        }
        display_capacity(f->capacity, snapshot->meter.charge_ma_us);
        display_time(f->elapsed, snapshot->elapsed_ms);
        f->fault = snapshot->pwm.fault;
        display_pulse(f->pulse, snapshot->pwm.width_us, f->fault);
    }
    return true;
}

void display_meter_row(const display_frame_t *frame, const display_rect_t *rect,
                       unsigned offset, uint16_t pixels[DISPLAY_WIDTH])
{
    unsigned y = rect->y + offset;
    const display_fields_t *f = &frame->fields;
    memset(pixels + rect->x, 0, rect->width * sizeof(*pixels));
    if (y == 100 || y == 201 || y == 225)
    {
        memset(pixels, 0xFF, DISPLAY_WIDTH * sizeof(*pixels));
    }
    else if (y < 201)
    {
        draw_band(frame, rect, y, pixels);
    }
    else if (y < 225)
    {
        pixels[120] = WHITE;
        if (rect->x < 120 && y >= 205 && y < 221)
        {
            unsigned x = 60U - 4U * strlen(f->power);
            display_text_row(pixels + x, 120U - x, y - 205, f->power, &wm_font_8x16, 1, MAGENTA);
        }
        for (unsigned x = 121; x <= 120U + f->bar; ++x)
        {
            pixels[x] = MAGENTA;
        }
    }
    else if (y >= 228 && y < 238)
    {
        draw_footer(f, y - 228, pixels);
    }
}

void display_fast_row(unsigned y, uint16_t pixels[DISPLAY_WIDTH])
{
    memset(pixels, 0, DISPLAY_WIDTH * sizeof(*pixels));
    if (y >= 104 && y < 136)
    {
        display_text_row(pixels + 48, 224, y - 104, "PC STREAM MODE", &wm_font_8x16, 2, WHITE);
    }
}

// -----------------------------------------------------------------------------
// History and per-boot scales
// -----------------------------------------------------------------------------

static bool prepare_plots(display_frame_t *frame, const wm_runtime_snapshot_t *snapshot)
{
    const wm_snapshot_t *meter = &snapshot->meter;
    unsigned width = DISPLAY_WIDTH - 1U - display_divider(snapshot->large);
    uint16_t highest[WM_CHANNEL_COUNT] = {0};
    for (unsigned age = 0; age < width; ++age)
    {
        uint16_t pair[WM_CHANNEL_COUNT];
        bool valid = age < meter->history.count && runtime_history(&meter->history, age, pair);
        for (unsigned ch = 0; ch < WM_CHANNEL_COUNT; ++ch)
        {
            frame->trace[ch][width - 1U - age].raw = valid ? pair[ch] : WM_HISTORY_GAP;
            if (valid && pair[ch] > highest[ch])
            {
                highest[ch] = pair[ch];
            }
        }
    }

    /* The writer can advance while copying. Do not let overwritten values
     * affect the permanent range or reach the first LCD transaction. */
    wm_runtime_snapshot_t check;
    runtime_snapshot(&check);
    if (check.large != snapshot->large || !wm_history_intact(meter, &check.meter, width))
    {
        return false;
    }

    for (unsigned ch = 0; ch < WM_CHANNEL_COUNT; ++ch)
    {
        const wm_curve_t *curve = &meter->curves.channel[ch];
        /* Insertion peaks include missed frames. Reprojecting the visible
         * maximum also handles a higher gain selected during calibration. */
        uint32_t peak = wm_convert_q4(curve, highest[ch]);
        if (peak < meter->history.peak[ch])
        {
            peak = meter->history.peak[ch];
        }
        const uint32_t *range = ranges[ch];
        while (peak > *range && range != &ranges[ch][4] && range[1])
        {
            ++range;
        }
        if (*range > frame->limit[ch])
        {
            frame->limit[ch] = *range;
        }
        project(frame->trace[ch], width, curve, frame->limit[ch]);
    }
    return true;
}

static void project(display_column_t *columns, unsigned width, const wm_curve_t *curve,
                    uint32_t limit)
{
    unsigned previous = 100;
    for (unsigned i = 0; i < width; ++i)
    {
        display_column_t *col = &columns[i];
        if (col->raw == WM_HISTORY_GAP)
        {
            col->y.top = 100;
            col->y.bottom = 0;
            previous = 100;
            continue;
        }
        uint32_t value = wm_convert_q4(curve, col->raw);
        unsigned y = value >= limit ? 0 : 99U - (99U * value + limit / 2U) / limit;
        col->y.top = previous < y ? previous : y;
        col->y.bottom = previous < 100 && previous > y ? previous : y;
        previous = y;
    }
}

// -----------------------------------------------------------------------------
// Text, plot bands and bar
// -----------------------------------------------------------------------------

static void draw_band(const display_frame_t *frame, const display_rect_t *rect,
                      unsigned y, uint16_t *pixels)
{
    const display_fields_t *f = &frame->fields;
    wm_channel_t ch = y < 100 ? WM_VOLTAGE : WM_CURRENT;
    unsigned row = y < 100 ? y : y - 101U;
    unsigned d = display_divider(f->large);
    unsigned scale = f->large ? 4U : 1U;
    unsigned top = 50U - 8U * scale;
    uint16_t color = ch == WM_VOLTAGE ? YELLOW : CYAN;
    pixels[d] = WHITE;
    if (rect->x < d && row >= top && row < top + 16U * scale)
    {
        const char *text = ch == WM_VOLTAGE ? f->voltage : f->current;
        unsigned x = d - 4U - strlen(text) * 8U * scale;
        display_text_row(pixels + x, d - x, row - top, text, &wm_font_8x16, scale, color);
    }
    if (rect->x + rect->width > d + 1U)
    {
        const display_column_t *col = frame->trace[ch];
        for (unsigned x = d + 1; x < DISPLAY_WIDTH; ++x, ++col)
        {
            if (row >= col->y.top && row <= col->y.bottom)
            {
                pixels[x] = color;
            }
        }
    }
}

static void draw_footer(const display_fields_t *f, unsigned y, uint16_t *pixels)
{
    unsigned time_x = (DISPLAY_WIDTH - 5U * strlen(f->elapsed)) / 2U;
    unsigned pulse_x = DISPLAY_WIDTH - 5U * strlen(f->pulse);
    display_text_row(pixels, 75, y, f->capacity, &wm_font_5x10, 1, WHITE);
    display_text_row(pixels + time_x, 55, y, f->elapsed, &wm_font_5x10, 1, WHITE);
    display_text_row(pixels + pulse_x, DISPLAY_WIDTH - pulse_x, y, f->pulse,
                     &wm_font_5x10, 1, f->fault ? RED : WHITE);
}

unsigned display_divider(bool large)
{
    return large ? 200U : 56U;
}

static unsigned power_width(uint32_t mw)
{
    /* Largest drawable integer width whose square is at most P_mW / 200. */
    unsigned lo = 0, hi = 200;
    while (hi - lo > 1)
    {
        unsigned mid = (hi + lo) / 2;
        if (mid * mid * 200U <= mw)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}
