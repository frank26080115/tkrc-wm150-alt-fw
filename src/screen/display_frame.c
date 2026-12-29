/*
 * A screen update takes many passes through the main loop. To keep the numbers and plots in
 * agreement, this file prepares them from a single snapshot of the meter. It works out where
 * each trace crosses each column and formats the labels once. The display code can then ask
 * for one row of pixels at a time without keeping a full screen image in RAM.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "screen/display_frame.h"

#include "screen/display_text.h"

#include <string.h>

#define WHITE          0xFFFFU
#define DIVIDER        0xAD55U /* #AAAAAA in RGB565 */
#define YELLOW         0xFFE0U
#define CYAN           0x46FFU
#define MAGENTA        0xF81FU
#define RED            0xF800U
#define GRID_GREY      0x2104U /* #222222 in RGB565 */
#define GRID_STEP      40U     /* One second at 25 ms per history column. */
#define TOTAL_DWELL_MS 2000U

#if WM_COMPACT_FONTS
#define RAMP(c) {0, (c)}
/* Same rows 26..73 as native 64. Roboto 16 has no pixel below the baseline. */
#define LARGE_BASELINE 74
#else
#define LARGE_BASELINE 73
/* Precompute the four-bit coverage ramps in RGB565, rounded per channel. */
#define LEVEL(c, a)    (((c) * (a) + 7U) / 15U)
#define SHADE(c, a)    ((LEVEL((c) >> 11, a) << 11) | (LEVEL(((c) >> 5) & 63U, a) << 5) | LEVEL((c) & 31U, a))
#define RAMP(c)                                                                                                        \
    {SHADE(c, 0),                                                                                                      \
     SHADE(c, 1),                                                                                                      \
     SHADE(c, 2),                                                                                                      \
     SHADE(c, 3),                                                                                                      \
     SHADE(c, 4),                                                                                                      \
     SHADE(c, 5),                                                                                                      \
     SHADE(c, 6),                                                                                                      \
     SHADE(c, 7),                                                                                                      \
     SHADE(c, 8),                                                                                                      \
     SHADE(c, 9),                                                                                                      \
     SHADE(c, 10),                                                                                                     \
     SHADE(c, 11),                                                                                                     \
     SHADE(c, 12),                                                                                                     \
     SHADE(c, 13),                                                                                                     \
     SHADE(c, 14),                                                                                                     \
     SHADE(c, 15)}
#endif

static const uint16_t white[WM_MASK_LEVELS] = RAMP(WHITE);
static const uint16_t volts[WM_MASK_LEVELS] = RAMP(YELLOW);
static const uint16_t amps[WM_MASK_LEVELS]  = RAMP(CYAN);
static const uint16_t watts[WM_MASK_LEVELS] = RAMP(MAGENTA);

_Static_assert(sizeof(display_column_t) == 2, "Plot storage budget");

static const uint32_t ranges[WM_CHANNEL_COUNT][5] = {
    [WM_CURRENT] = {10000, 20000, 40000, 80000, 160000}, [WM_VOLTAGE] = {10000, 25000, 50000}};

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static bool     prepare_plots(display_frame_t* frame, const wm_runtime_snapshot_t* snapshot);
static void     project(display_column_t* columns, unsigned width, const wm_curve_t* curve, uint32_t limit);
static void     position_reading(display_reading_t* label, bool large, bool current);
static void     draw_band(const display_frame_t* frame, const display_rect_t* rect, unsigned y, uint16_t* pixels);
static void     draw_reading(const display_fields_t* f, bool current, int row, uint16_t* pixels);
static void     draw_footer(const display_fields_t* f, unsigned y, uint16_t* pixels);
static unsigned power_width(uint32_t mw);

// -----------------------------------------------------------------------------
// Frame preparation and rendering
// -----------------------------------------------------------------------------

bool display_prepare(display_frame_t* frame, const wm_runtime_snapshot_t* snapshot, bool latch_numbers)
{
    if (!prepare_plots(frame, snapshot))
    {
        return false;
    }
    display_fields_t* f              = &frame->fields;
    bool              layout_changed = f->large != snapshot->large;
    f->large                         = snapshot->large;
    f->revision                      = snapshot->meter.revision;
    wm_live_values_t values          = wm_live_values(&snapshot->meter);
    f->bar                           = snapshot->meter.fresh ? power_width(values.power_mw) : 0;
    /* Plots and the power bar refresh twice as often as the digits. Keep the
     * previous text between numeric updates so the readings are easier to follow. */
    if (latch_numbers)
    {
        if (snapshot->meter.fresh)
        {
            display_voltage(f->voltage.text, values.voltage_mv);
            display_current(f->current.text, values.current_ma);
            display_power(f->power, values.power_mw);
        }
        else
        {
            memcpy(f->voltage.text, "--.-V", sizeof "--.-V");
            memcpy(f->current.text, "--.-A", sizeof "--.-A");
            memcpy(f->power, "--W", sizeof "--W");
        }
        f->power_x = 60U - display_mask_width(&wm_roboto_16, f->power, strlen(f->power)) / 2U;
        /* One cycle is two seconds of mAh followed by two seconds of Wh.
         * Keep the time left over after whole cycles. For example, after
         * 6.5 s we are 2.5 s into the next cycle, so show Wh even if
         * the LCD was busy when the switch was due. */
        uint32_t elapsed = snapshot->now_ms - frame->totals_cycle_ms;
        uint32_t phase   = elapsed % (2U * TOTAL_DWELL_MS);
        frame->totals_cycle_ms += elapsed - phase;
        if (phase < TOTAL_DWELL_MS)
        {
            display_capacity(f->capacity, snapshot->meter.charge_ma_us);
        }
        else
        {
            display_energy(f->capacity, snapshot->meter.energy_wh, snapshot->meter.energy_remainder_uw_us);
        }
        display_time(f->elapsed, snapshot->elapsed_ms);
        f->pwm_off = !snapshot->pwm.active;
        display_pulse(f->pulse, snapshot->pwm.width_us, f->pwm_off);
    }
    if (latch_numbers || layout_changed)
    {
        position_reading(&f->voltage, f->large, false);
        position_reading(&f->current, f->large, true);
    }
    return true;
}

void display_meter_row(const display_frame_t* frame,
                       const display_rect_t*  rect,
                       unsigned               offset,
                       uint16_t               pixels[DISPLAY_WIDTH])
{
    unsigned                y = rect->y + offset;
    const display_fields_t* f = &frame->fields;
    /* y and the pixel indices are absolute screen coordinates even when
     * only a small field changed. Clear that strip to erase the previous
     * digits. send_next_row() sends only this part of the row to the LCD. */
    memset(pixels + rect->x, 0, rect->width * sizeof(*pixels));
    if (y == 100 || y == 201 || y == 225)
    {
        for (unsigned x = 0; x < DISPLAY_WIDTH; ++x)
        {
            pixels[x] = DIVIDER;
        }
    }
    else if (y < 201)
    {
        draw_band(frame, rect, y, pixels);
    }
    else if (y < 225)
    {
        pixels[120] = DIVIDER;
        if (rect->x < 120 && y >= POWER_TEXT_TOP && y < POWER_TEXT_TOP + POWER_TEXT_HEIGHT)
        {
            int baseline = POWER_TEXT_TOP + POWER_TEXT_HEIGHT;
            display_mask_row(pixels,
                             120,
                             f->power_x,
                             (int)y - baseline,
                             &wm_roboto_16,
                             f->power,
                             strlen(f->power),
                             watts);
        }
        if (y >= POWER_BAR_TOP && y < POWER_BAR_TOP + POWER_BAR_HEIGHT)
        {
            for (unsigned x = 121; x <= 120U + f->bar; ++x)
            {
                pixels[x] = MAGENTA;
            }
        }
    }
    else if (y >= 229 && y < 237)
    {
        draw_footer(f, y - 229, pixels);
    }
}

void display_fast_row(unsigned y, uint16_t pixels[DISPLAY_WIDTH])
{
    memset(pixels, 0, DISPLAY_WIDTH * sizeof(*pixels));
    static const char label[] = "PC STREAM MODE";
    if (y >= 114 && y < 126)
    {
        unsigned n     = sizeof label - 1U;
        unsigned width = display_mask_width(&wm_roboto_16, label, n);
        display_mask_row(pixels,
                         DISPLAY_WIDTH,
                         (DISPLAY_WIDTH - width) / 2U,
                         (int)y - 126,
                         &wm_roboto_16,
                         label,
                         n,
                         white);
    }
}

// -----------------------------------------------------------------------------
// History and per-boot scales
// -----------------------------------------------------------------------------

static bool prepare_plots(display_frame_t* frame, const wm_runtime_snapshot_t* snapshot)
{
    const wm_snapshot_t* meter = &snapshot->meter;
    /* The divider itself takes one column. Fill the remaining columns from right
     * to left, starting with age zero, the newest history entry. */
    unsigned width                     = DISPLAY_WIDTH - 1U - display_divider(snapshot->large);
    uint16_t highest[WM_CHANNEL_COUNT] = {0};
    for (unsigned age = 0; age < width; ++age)
    {
        uint16_t pair[WM_CHANNEL_COUNT];
        bool     valid = age < meter->history.count && runtime_history(&meter->history, age, pair);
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
        const wm_curve_t* curve = &meter->curves.channel[ch];
        /* Insertion peaks include missed frames. Reprojecting the visible
         * maximum also handles a higher gain selected during calibration. */
        uint32_t peak = wm_convert_q4(curve, highest[ch]);
        if (peak < meter->history.peak[ch])
        {
            peak = meter->history.peak[ch];
        }
        /* Choose the smallest listed scale that fits the peak. A zero ends the
         * shorter voltage list. Scales only grow during a run so the graph stays
         * steady when a peak scrolls away. */
        const uint32_t* range = ranges[ch];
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

static void project(display_column_t* columns, unsigned width, const wm_curve_t* curve, uint32_t limit)
{
    /* Rows run from 0 to 99. Use 100 to mean there is no point to join to,
     * including immediately after a gap. A gap has top greater than bottom so no
     * row can paint it. */
    unsigned previous = 100;
    for (unsigned i = 0; i < width; ++i)
    {
        display_column_t* col = &columns[i];
        if (col->raw == WM_HISTORY_GAP)
        {
            col->y.top    = 100;
            col->y.bottom = 0;
            previous      = 100;
            continue;
        }
        uint32_t value = wm_convert_q4(curve, col->raw);
        /* The baseline stays at row 99. Even clipped peaks leave the margin black. */
        unsigned y = value >= limit ? PLOT_TOP_MARGIN : 99U - ((PLOT_HEIGHT - 1U) * value + limit / 2U) / limit;
        /* Fill the vertical distance between neighboring samples. Drawing only one
         * pixel per column would leave holes on steep changes. */
        col->y.top    = previous < y ? previous : y;
        col->y.bottom = previous < 100 && previous > y ? previous : y;
        previous      = y;
    }
}

// -----------------------------------------------------------------------------
// Text, plot bands and bar
// -----------------------------------------------------------------------------

static void position_reading(display_reading_t* label, bool large, bool current)
{
    /* Measure once per numeric update. Roboto 16's A extends one pixel
     * past its advance, so shift that label one pixel left. */
    unsigned divider = display_divider(large);
    unsigned right   = divider - (large ? 7U : 4U) - (current ? 1U : 0U);
    unsigned length  = strlen(label->text);
    if (!large)
    {
        unsigned width = display_mask_width(&wm_roboto_16, label->text, length);
        if (width <= right - 4U)
        {
            label->x          = right - width;
            label->count      = length;
            label->unit_count = 0;
            return;
        }
    }

    /* Large readings center independently of the unit. Extreme calibration
     * gains can overflow a small label. Keep those units below the number. */
    const wm_mask_font_t* font = large ? &wm_roboto_large : &wm_roboto_16;
    label->count               = strspn(label->text, "0123456789.-");
    unsigned width             = display_mask_width(font, label->text, label->count);
    label->x                   = large ? divider / 2U - width / 2U : divider - 4U - width;
    label->unit_count          = length - label->count;
    label->unit_x = right - display_mask_width(&wm_roboto_16, label->text + label->count, label->unit_count);
}

static void draw_band(const display_frame_t* frame, const display_rect_t* rect, unsigned y, uint16_t* pixels)
{
    const display_fields_t* f     = &frame->fields;
    wm_channel_t            ch    = y < 100 ? WM_VOLTAGE : WM_CURRENT;
    unsigned                row   = y < 100 ? y : y - 101U;
    unsigned                d     = display_divider(f->large);
    uint16_t                color = ch == WM_VOLTAGE ? YELLOW : CYAN;
    pixels[d]                     = DIVIDER;
    if (rect->x < d)
    {
        draw_reading(f, ch == WM_CURRENT, row, pixels);
    }
    if (row >= PLOT_TOP_MARGIN && rect->x + rect->width > d + 1U)
    {
        /* Fixed dots behind the trace. Only touch grid columns on alternate
         * rows, counting back from the newest sample at the right edge. */
        if (((row - PLOT_TOP_MARGIN) & 1U) == 0)
        {
            unsigned x = DISPLAY_WIDTH - 1U;
            while (x > d + GRID_STEP)
            {
                x -= GRID_STEP;
                pixels[x] = GRID_GREY;
            }
        }
        const display_column_t* col = frame->trace[ch];
        for (unsigned x = d + 1; x < DISPLAY_WIDTH; ++x, ++col)
        {
            if (row >= col->y.top && row <= col->y.bottom)
            {
                pixels[x] = color;
            }
        }
    }
}

static void draw_reading(const display_fields_t* f, bool current, int row, uint16_t* pixels)
{
    const display_reading_t* label   = current ? &f->current : &f->voltage;
    const uint16_t*          shades  = current ? amps : volts;
    unsigned                 divider = display_divider(f->large);
    if (f->large ? (row >= 26 && row < 74) : (row >= 44 && row < 56))
    {
        const wm_mask_font_t* font = f->large ? &wm_roboto_large : &wm_roboto_16;
        display_mask_row(pixels,
                         divider,
                         label->x,
                         row - (f->large ? LARGE_BASELINE : 56),
                         font,
                         label->text,
                         label->count,
                         shades);
    }
    else if (label->unit_count)
    {
        display_mask_row(pixels,
                         divider,
                         label->unit_x,
                         row - (f->large ? 18 : 72),
                         &wm_roboto_16,
                         label->text + label->count,
                         label->unit_count,
                         shades);
    }
}

static void draw_footer(const display_fields_t* f, unsigned y, uint16_t* pixels)
{
    unsigned time_x  = (DISPLAY_WIDTH - 8U * strlen(f->elapsed)) / 2U;
    unsigned pulse_x = DISPLAY_WIDTH - 2U - 8U * strlen(f->pulse);
    display_text_row(pixels + 2, 104, y, f->capacity, &wm_unscii_8, 1, WHITE);
    display_text_row(pixels + time_x, 80, y, f->elapsed, &wm_unscii_8, 1, WHITE);
    display_text_row(pixels + pulse_x, DISPLAY_WIDTH - pulse_x, y, f->pulse, &wm_unscii_8, 1, f->pwm_off ? RED : WHITE);
}

unsigned display_divider(bool large)
{
    return large ? 200U : 56U;
}

static unsigned power_width(uint32_t mw)
{
    /* The bar uses a square-root scale so small loads remain visible.
     * A width of 10 pixels needs 200 * 10 * 10 mW (20 W), and 20 pixels
     * needs 80 W. Search for the largest width the reading supports.
     * hi is excluded, leaving at most 199 pixels beside the divider. */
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
