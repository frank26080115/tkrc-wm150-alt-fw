/*
 * Live current, power and servo measurements. The stock screen's callback
 * table at 0x08015280 supplies the full redraw (0x0800F12C) and incremental
 * update (0x0800F35C). Only one screen is active, so its state is static.
 */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "screen.h"

#include "data/lcd_assets.h"
#include "drawing.h"
#include "lcd.h"
#include "wm_consts.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------

#define TRACE_SAMPLES 249U
#define BAR_HEIGHT    63

_Static_assert(WM_HISTORY_LENGTH >= TRACE_SAMPLES, "History is too short for the chart");

/* RGB565 results of the conversions in the full redraw callback. */
enum
{
    BACKGROUND = 0x1126,
    GAUGE_TICK = 0x0A8E,
    GAUGE_LABEL = 0xDEDB,
    ACCENT = 0x03B5,
    LABEL = 0xAD55,
    SEPARATOR = 0x21EA,
    SCALE = 0xB596,
    BAR_OUTLINE = 0x630C,
    GRID = 0x39E7,
    BLACK = 0x0000,
    WHITE = 0xFFFF,
    RED = 0xF800,
    BLUE = 0x001F,
    YELLOW = 0xFFE0
};

// -----------------------------------------------------------------------------
// Types and state
// -----------------------------------------------------------------------------

typedef struct
{
    int tip_x, tip_y;
    int base_x, base_y;
} needle_t;

static struct
{
    needle_t needle;
    uint32_t gauge_range_ma;
    uint32_t smoothed_ma;
    uint32_t current_centiamp;
    uint32_t watts;
    uint32_t decivolts;
    uint32_t seconds;
    uint32_t trace_tick;
    uint32_t total_tick;
    uint16_t pulse_us;
    uint8_t voltage_debounce;
    uint8_t bar_height;
    uint8_t previous_trace[TRACE_SAMPLES];
    char total[16];
} display;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static void display_readouts(const wm_measurements_t *m, bool redraw);
static void display_startup_prompt(void);
static void display_current_history(const wm_measurements_t *m);
static void display_current_gauge(uint32_t current_ma, bool redraw);
static void display_power_bars(uint32_t watts, bool redraw);
static void display_current(uint32_t current_ma, bool redraw);
static void display_power(uint32_t watts, bool redraw);
static void display_pulse_width(uint16_t pulse_us, bool redraw);
static void display_voltage(uint32_t voltage_mv, bool redraw);
static void display_capacity_and_energy(const wm_measurements_t *m, bool redraw);
static void display_elapsed_time(uint32_t seconds, bool redraw);
static void draw_current_history_grid(void);
static void draw_gauge_scale(void);
static needle_t rotate_gauge_points(float radians);
static void draw_needle(needle_t needle, uint16_t color);
static int bar_height(int total, int bar);

// -----------------------------------------------------------------------------
// Main Flow
// -----------------------------------------------------------------------------

void draw_measurement_screen(const wm_measurements_t *m)
{
    lcd_clear(BACKGROUND);
    lcd_draw_indexed_image(60, 55, &wm_ammeter_image);
    lcd_fill_rect(1, 138, 250, 237, BLACK);
    draw_current_history_grid();

    /* The stock redraw selects the English table unconditionally. */
    lcd_draw_text_14px(254,   8, "Signal",    LABEL, BACKGROUND);
    lcd_draw_text_14px(254,  28, "Cycle:",    LABEL, BACKGROUND);
    lcd_draw_text_14px(254,  68, "Pulse:",    LABEL, BACKGROUND);
    lcd_draw_text_14px(254, 110, "Voltage:",  LABEL, BACKGROUND);
    lcd_draw_text_14px(254, 152, "Capacity:", LABEL, BACKGROUND);
    lcd_draw_text_14px(254, 194, "Time:",     LABEL, BACKGROUND);
    lcd_draw_text_16px(254, 46, "20.0ms", WHITE, BACKGROUND);
    for (int y = 107; y <= 191; y += 42)
    {
        lcd_draw_horizontal_line(254, 315, y, SEPARATOR);
    }

    display_readouts(m, true);
    if (m->startup_guard)
    {
        display_startup_prompt();
    }
}

void update_measurement_screen(const wm_measurements_t *m)
{
    if (m->startup_guard)
    {
        return;
    }
    if (m->elapsed_ms - display.trace_tick >= 100U)
    {
        display.trace_tick = m->elapsed_ms;
        display_current_history(m);
    }
    display_readouts(m, false);
}

static void display_readouts(const wm_measurements_t *m, bool redraw)
{
    uint32_t watts = m->power_mw / 1000U;

    /* The gauge uses the previous frame's smoothed current. */
    display_current_gauge(m->current_ma, redraw);
    display_power_bars(watts, redraw);
    display_current(m->current_ma, redraw);
    display_power(watts, redraw);
    display_pulse_width(m->pulse_width_us, redraw);
    display_voltage(m->voltage_mv, redraw);
    display_capacity_and_energy(m, redraw);
    display_elapsed_time(m->elapsed_ms / 1000U, redraw);
}

static void display_startup_prompt(void)
{
    lcd_draw_rect_outline(87, 90, 241, 121, BLUE);
    lcd_fill_rect(88, 91, 240, 120, YELLOW);
    lcd_draw_horizontal_line(241, 250, 94, BLUE);
    lcd_draw_line(241, 103, 250, 95, BLUE);
    for (int row = 0; row < 8; ++row)
    {
        lcd_draw_horizontal_line(241, 248 - row, 95 + row, YELLOW);
    }
    lcd_draw_text_14px(94,  92, "Please pay attention", BLUE, YELLOW);
    lcd_draw_text_14px(94, 106, "to the knob position!", BLUE, YELLOW);
}

// -----------------------------------------------------------------------------
// Trace, gauge and power bars
// -----------------------------------------------------------------------------

static void display_current_history(const wm_measurements_t *m)
{
    /* Start at 10 A full scale and double it whenever a new peak requires it. */
    unsigned shift = 0;
    for (unsigned range = 100U; range < m->peak_current_deciamps && range <= UINT16_MAX; range *= 2U)
    {
        ++shift;
    }

    draw_current_history_grid();
    unsigned index = (m->history_index + WM_HISTORY_LENGTH - TRACE_SAMPLES) % WM_HISTORY_LENGTH;
    uint8_t previous = 0;
    for (unsigned column = 0; column < TRACE_SAMPLES; ++column)
    {
        unsigned sample = m->history[index] >> shift;
        index = (index + 1U) % WM_HISTORY_LENGTH;
        uint8_t height = sample > 99U ? 99U : sample;
        if (column != 0U)
        {
            int x = (int)column + 1;
            const uint8_t *old = &display.previous_trace[column - 1U];
            lcd_draw_line(x, 237 - old[0], x, 237 - old[1], BLACK);
            lcd_draw_line(x, 237 - previous, x, 237 - height, RED);
            display.previous_trace[column - 1U] = previous;
        }
        previous = height;
    }
    display.previous_trace[TRACE_SAMPLES - 1U] = previous;

    char text[32];
    unsigned peak = m->peak_current_deciamps;
    snprintf(text, sizeof(text), "Max:%u.%uA  %uW", peak / 10U, peak % 10U,
             (unsigned)(m->peak_power_mw / 1000U));
    lcd_draw_text_7x14(5, 143, text, SCALE, BLACK);
}

static void display_current_gauge(uint32_t current_ma, bool redraw)
{
    /* As in the stock renderer the range only increases until a full redraw. */
    if (redraw)
    {
        display.gauge_range_ma = 16000U;
        draw_gauge_scale();
    }
    else if (current_ma > display.gauge_range_ma + 100U && display.gauge_range_ma < 160000U)
    {
        display.gauge_range_ma = display.gauge_range_ma == 16000U ? 64000U : 160000U;
        draw_gauge_scale();
    }

    uint32_t limited_ma = display.smoothed_ma > 160000U ? 160000U : display.smoothed_ma;
    float degrees = 360.0f - (240.0f * ((float)limited_ma / display.gauge_range_ma) + 60.0f);
    needle_t needle = rotate_gauge_points(degrees * 0.01745329238f);
    if (!redraw)
    {
        if (needle.tip_x == display.needle.tip_x && needle.tip_y == display.needle.tip_y)
        {
            return;
        }
        draw_needle(display.needle, BACKGROUND);
    }
    draw_needle(needle, ACCENT);
    display.needle = needle;
}

static void display_power_bars(uint32_t watts, bool redraw)
{
    static const uint16_t colors[] = {0x8E03, 0xF4C0, 0xE009};
    static const char *const labels[] = {"1000", "2000", "3000"};
    int height = watts >= 3000U ? 3 * BAR_HEIGHT : (int)(watts * BAR_HEIGHT / 1000U);
    if (!redraw && height == display.bar_height)
    {
        return;
    }

    /* Each 1000 W tube fills from its own baseline. Paint only the change. */
    for (int bar = 0; bar < 3; ++bar)
    {
        int x = 167 + 29 * bar;
        if (redraw)
        {
            lcd_draw_text_5x10(x - 9, 15, labels[bar], SCALE, BACKGROUND);
            lcd_draw_vertical_line(x - 4, 30, 93, BAR_OUTLINE);
            lcd_draw_vertical_line(x + 4, 30, 93, BAR_OUTLINE);
            lcd_draw_circle_quadrants(x, 30, 4, 0x03, BAR_OUTLINE);
            lcd_draw_circle_quadrants(x, 93, 4, 0x0C, BAR_OUTLINE);
            lcd_fill_circle(x, 93, 3, colors[bar]);
        }
        int old = redraw ? 0 : bar_height(display.bar_height, bar);
        int next = bar_height(height, bar);
        if (old == next)
        {
            continue;
        }
        if (old > next)
        {
            lcd_fill_rect(x - 3, 93 - old, x + 3, 93 - next, BACKGROUND);
            lcd_fill_circle(x, 93 - old, 3, BACKGROUND);
        }
        else
        {
            lcd_fill_rect(x - 3, 93 - next, x + 3, 93 - old, colors[bar]);
        }
        lcd_fill_circle(x, 93 - next, 3, colors[bar]);
    }
    display.bar_height = height;
}

// -----------------------------------------------------------------------------
// Numeric readouts
// -----------------------------------------------------------------------------

static void display_current(uint32_t current_ma, bool redraw)
{
    display.smoothed_ma = (3U * display.smoothed_ma + current_ma) / 4U;
    unsigned centiamp = display.smoothed_ma / 10U;
    if (redraw || centiamp != display.current_centiamp)
    {
        char text[16];
        snprintf(text, sizeof(text), "%3u.%02uA", centiamp / 100U, centiamp % 100U);
        lcd_draw_text_10x20(45, 110, text, WHITE, ACCENT);
        display.current_centiamp = centiamp;
    }
    if (redraw)
    {
        lcd_draw_text_10x20(35, 110, "(", ACCENT, BACKGROUND);
        lcd_draw_text_10x20(115, 110, ")", ACCENT, BACKGROUND);
    }
}

static void display_power(uint32_t watts, bool redraw)
{
    if (redraw || watts != display.watts)
    {
        char text[16];
        snprintf(text, sizeof(text), "%4uW", (unsigned)watts);
        lcd_draw_text_10x20(176, 110, text, WHITE, ACCENT);
        display.watts = watts;
    }
    if (redraw)
    {
        lcd_draw_text_10x20(166, 110, "(", ACCENT, BACKGROUND);
        lcd_draw_text_10x20(226, 110, ")", ACCENT, BACKGROUND);
    }
}

static void display_pulse_width(uint16_t pulse_us, bool redraw)
{
    if (redraw || pulse_us != display.pulse_us)
    {
        char text[8];
        snprintf(text, sizeof(text), "%uus", (unsigned)pulse_us);
        lcd_draw_text_16px(254, 86, text, WHITE, pulse_us > WM_PULSE_GUARD_US ? RED : ACCENT);
        lcd_draw_pixel(254, 86, BACKGROUND);
        lcd_draw_pixel(254, 101, BACKGROUND);
        lcd_draw_pixel(301, 86, BACKGROUND);
        lcd_draw_pixel(301, 101, BACKGROUND);
        display.pulse_us = pulse_us;
    }
}

static void display_voltage(uint32_t voltage_mv, bool redraw)
{
    unsigned decivolts = voltage_mv / 100U;
    if (!redraw)
    {
        if (decivolts == display.decivolts)
        {
            display.voltage_debounce = 0U;
            return;
        }
        /* A one-digit change must persist for eleven screen refreshes. */
        if ((decivolts == display.decivolts + 1U || decivolts + 1U == display.decivolts)
            && ++display.voltage_debounce <= 10U)
        {
            return;
        }
    }
    char text[16];
    snprintf(text, sizeof(text), "%u.%uV ", decivolts / 10U, decivolts % 10U);
    lcd_draw_text_16px(254, 128, text, WHITE, BACKGROUND);
    display.decivolts = decivolts;
    display.voltage_debounce = 0U;
}

static void display_capacity_and_energy(const wm_measurements_t *m, bool redraw)
{
    uint32_t elapsed = m->elapsed_ms - display.total_tick;
    char text[sizeof(display.total)] = {0};
    if (elapsed > 4000U)
    {
        display.total_tick = m->elapsed_ms;
    }
    else if (elapsed > 2000U)
    {
        unsigned mwh = m->energy_mwh;
        if (mwh < 100000000U)
        {
            snprintf(text, sizeof(text), "%uWh", mwh / 1000U);
        }
        else
        {
            snprintf(text, sizeof(text), "%ukWh", mwh / 1000000U);
        }
    }
    else
    {
        unsigned mah = m->capacity_mah;
        if (mah < 1000U)
        {
            snprintf(text, sizeof(text), "%umAh", mah);
        }
        else if (mah < 1000000U)
        {
            snprintf(text, sizeof(text), "%u.%uAh", mah / 1000U, (mah / 100U) % 10U);
        }
        else if (mah < 100000000U)
        {
            snprintf(text, sizeof(text), "%uAh", mah / 1000U);
        }
        else
        {
            snprintf(text, sizeof(text), "%ukAh", mah / 1000000U);
        }
    }
    if (redraw || strcmp(display.total, text) != 0)
    {
        memcpy(display.total, text, sizeof(text));
        /* Clear the remainder when alternating between units. */
        for (size_t i = strlen(text); i < 7U; ++i)
        {
            text[i] = ' ';
        }
        lcd_draw_text_16px(254, 170, text, WHITE, BACKGROUND);
    }
}

static void display_elapsed_time(uint32_t seconds, bool redraw)
{
    if (redraw || seconds != display.seconds)
    {
        char text[16];
        snprintf(text, sizeof(text), "%03u:%02u", (unsigned)(seconds / 60U),
                 (unsigned)(seconds % 60U));
        lcd_draw_text_16px(254, 212, text, WHITE, BACKGROUND);
        display.seconds = seconds;
    }
}

// -----------------------------------------------------------------------------
// Drawing helpers
// -----------------------------------------------------------------------------

static void draw_current_history_grid(void)
{
    for (int x = 10; x < 250; x += 10)
    {
        int length = x % 50 == 0 ? 4 : 2;
        lcd_draw_vertical_line(x, 138, 138 + length, GRID);
        lcd_draw_vertical_line(x, 237 - length, 237, GRID);
        lcd_draw_pixel(x, 187, GRID);
    }
    for (int y = 147; y < 237; y += 10)
    {
        int length = y == 187 ? 4 : 2;
        lcd_draw_horizontal_line(1, 1 + length, y, GRID);
        lcd_draw_horizontal_line(250 - length, 250, y, GRID);
        for (int x = 50; x < 250; x += 50)
        {
            lcd_draw_pixel(x, y, GRID);
        }
    }
}

static void draw_gauge_scale(void)
{
    /* Tick segments from 0x08015298. Label origins move left as digits grow. */
    static const uint8_t ticks[8][4] = {
        {18, 87, 26, 85}, {17, 56, 24, 58}, {30, 28, 36, 33}, {59, 14, 61, 20},
        {92, 14, 90, 21}, {118, 30, 112, 35}, {133, 56, 126, 58}, {135, 87, 126, 85}
    };
    static const uint8_t label_x[] = {25, 17, 25, 45, 72, 99, 119, 127, 119};
    static const uint8_t label_y[] = {93, 65, 38, 18, 10, 18, 38, 65, 93};

    for (unsigned i = 0; i < 9U; ++i)
    {
        char text[8];
        unsigned amps = i * (display.gauge_range_ma / 8000U);
        int x = label_x[i] - (amps >= 100U ? 4 : amps >= 10U ? 2 : 0);
        snprintf(text, sizeof(text), "%u", amps);
        lcd_draw_text_5x10(x, label_y[i], text, GAUGE_LABEL, BACKGROUND);
    }
    for (unsigned i = 0; i < 8U; ++i)
    {
        lcd_draw_line(ticks[i][0], ticks[i][1], ticks[i][2], ticks[i][3], GAUGE_TICK);
    }
}

static needle_t rotate_gauge_points(float radians)
{
    /* The stock points (0,38) and (0,16) rotate about (75,70). */
    float sine = sinf(radians);
    float cosine = cosf(radians);
    return (needle_t){
        75 + (int)(38 * sine), 70 + (int)(38 * cosine),
        75 + (int)(16 * sine), 70 + (int)(16 * cosine)
    };
}

static void draw_needle(needle_t needle, uint16_t color)
{
    lcd_fill_circle(needle.tip_x, needle.tip_y, 3, color);
    lcd_draw_line(needle.tip_x, needle.tip_y, needle.base_x, needle.base_y, color);
}

static int bar_height(int total, int bar)
{
    int height = total - bar * BAR_HEIGHT;
    if (height < 0)
    {
        return 0;
    }
    return height > BAR_HEIGHT ? BAR_HEIGHT : height;
}
