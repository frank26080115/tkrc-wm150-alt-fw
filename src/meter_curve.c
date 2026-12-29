/*
 * The voltage and current sensors feed an analog-to-digital converter (ADC), which reports a
 * number of counts for each input. To turn those counts into millivolts and milliamps, we need
 * to know which count represents zero and how much the reading changes for each additional
 * count. With two reference points, A and B, the scale can change above A to correct for a
 * slight bend in the sensor response. This file checks the points and calculates both slopes
 * when settings change, saving that work on every scan. It also handles averages that fall
 * between whole ADC counts. The PC applies its own conversion to the raw fast stream.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "meter_curve.h"

#define NOMINAL_CURRENT_MA 160000U
#define NOMINAL_VOLTAGE_MV 19875U
#define NOMINAL_VOLTAGE_Q4 (1536U * 16U)

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static bool     prepare_channel(wm_curve_t* curve, const wm_channel_cal_t* cal, wm_channel_t channel);
static bool     valid_reference(wm_reference_t point, uint16_t zero_q4);
static uint64_t fixed_slope(uint32_t rise, uint16_t span);

// -----------------------------------------------------------------------------
// Public conversions
// -----------------------------------------------------------------------------

wm_channel_cal_t wm_calibration_points(const wm_settings_t* settings, wm_channel_t channel, wm_cal_mode_t mode)
{
    if (mode == WM_CAL_METER)
    {
        return settings->channel[channel];
    }
    /* A reference such as 1 A has one known current but two measured ADC counts.
     * Pick the count for the requested fast rate before building its curve. */
    const wm_fast_cal_t* f = &settings->fast[channel];
    unsigned             i = mode - WM_CAL_LOW;
    return (wm_channel_cal_t){.has_zero = f->has_zero,
                              .zero_q4  = f->zero_q4[i],
                              .a        = {f->a.value, f->a.adc_q4[i]},
                              .b        = {f->b.value, f->b.adc_q4[i]}};
}

bool wm_has_fast_calibration(const wm_settings_t* settings)
{
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        const wm_fast_cal_t* f = &settings->fast[i];
        if (f->has_zero || f->a.value || f->b.value)
        {
            return true;
        }
    }
    return false;
}

bool wm_curves_prepare(wm_curves_t* out, const wm_settings_t* settings)
{
    wm_curves_t candidate = {0};
    if (!settings || settings->font_policy > WM_FONT_LARGE ||
        (settings->fast_dual && !wm_has_fast_calibration(settings)))
    {
        return false;
    }
    for (unsigned i = 0; i < WM_CHANNEL_COUNT; ++i)
    {
        if (!prepare_channel(&candidate.channel[i], &settings->channel[i], i))
        {
            return false;
        }
        /* Validate the stream endpoints independently. The PC applies
         * their curves, so retain only the normal scan coefficients. */
        for (unsigned mode = WM_CAL_LOW; mode <= WM_CAL_HIGH; ++mode)
        {
            wm_channel_cal_t cal  = wm_calibration_points(settings, i, mode);
            wm_curve_t       fast = {0};
            if (cal.a.adc_q4 >= WM_ADC_Q4_MAX || cal.b.adc_q4 >= WM_ADC_Q4_MAX || !prepare_channel(&fast, &cal, i))
            {
                return false;
            }
        }
    }

    /* Both meter curves are monotonic. Test the worst case before publication. */
    uint32_t ma = wm_convert_q4(&candidate.channel[WM_CURRENT], WM_ADC_Q4_MAX);
    uint32_t mv = wm_convert_q4(&candidate.channel[WM_VOLTAGE], WM_ADC_Q4_MAX);
    if ((uint64_t)mv * ma / 1000U > UINT32_MAX)
    {
        return false;
    }
    if (out)
    {
        *out = candidate;
    }
    return true;
}

uint32_t wm_convert_q4(const wm_curve_t* curve, uint16_t adc_q4)
{
    if (adc_q4 <= curve->zero_q4 || adc_q4 > WM_ADC_Q4_MAX)
    {
        return 0;
    }
    /* Q4 means that 16 units represent one ADC count. Subtract the
     * measured zero first. Suppose zero is 100 counts, A is 120 counts
     * and the input reads 130. Then x starts at 30 counts (480 in Q4).
     * If we also have B, the upper segment starts at A, so subtract
     * the first span of 20 counts. Convert the remaining 10 with the
     * A-to-B slope and add the known mA or mV at A back at the end. */
    uint32_t x     = adc_q4 - curve->zero_q4;
    bool     upper = curve->span_q4[1] && x > curve->span_q4[0];
    if (upper)
    {
        x -= curve->span_q4[0];
    }
    /* The slope is stored multiplied by 2^32. Adding half a unit before shifting
     * right rounds to the nearest mV or mA. */
    uint64_t value = x * curve->slope_q32[upper] + (UINT64_C(1) << 31);
    return (upper ? curve->rise[0] : 0) + (uint32_t)(value >> 32);
}

uint32_t wm_convert_mean(const wm_curve_t* curve, uint32_t sum, uint32_t count)
{
    /* Apply the curve to the average raw reading. Dividing the sum now would lose
     * fractions of a count, so multiply the zero and bend point by the sample
     * count instead and divide at the end. */
    uint64_t x    = (uint64_t)sum * 16U;
    uint64_t zero = (uint64_t)curve->zero_q4 * count;
    if (!count || x <= zero || x > (uint64_t)WM_ADC_Q4_MAX * count)
    {
        return 0;
    }
    x -= zero;
    uint64_t knee  = (uint64_t)curve->span_q4[0] * count;
    bool     upper = curve->span_q4[1] && x > knee;
    if (upper)
    {
        x -= knee;
    }

    /* We want round(x * rise / (span * count)). The product x * rise
     * can overflow for a long log interval. Split x into whole spans and
     * a leftover distance. Each whole span contributes exactly one rise.
     * Add half the denominator to the leftover term to round the final
     * answer once, even when count is odd. */
    uint32_t span      = curve->span_q4[upper];
    uint32_t rise      = curve->rise[upper];
    uint64_t remainder = (x % span) * rise + (uint64_t)span * count / 2U;
    uint64_t scaled    = (x / span) * rise + remainder / span;
    return (upper ? curve->rise[0] : 0) + (uint32_t)(scaled / count);
}

uint32_t wm_power_mw(uint32_t mv, uint32_t ma)
{
    uint64_t power = (uint64_t)mv * ma / 1000U;
    return power > UINT32_MAX ? UINT32_MAX : (uint32_t)power;
}

// -----------------------------------------------------------------------------
// Calibration validation and slope preparation
// -----------------------------------------------------------------------------

static bool prepare_channel(wm_curve_t* curve, const wm_channel_cal_t* cal, wm_channel_t channel)
{
    if ((!cal->has_zero && cal->zero_q4) || cal->zero_q4 >= WM_ADC_Q4_MAX || !valid_reference(cal->a, cal->zero_q4) ||
        !valid_reference(cal->b, cal->zero_q4))
    {
        return false;
    }
    curve->zero_q4 = cal->zero_q4;
    /* A or B can be entered first. One point gives a single slope from zero. With
     * neither point set, use the nominal scale for this channel. */
    wm_reference_t first = cal->a.value ? cal->a : cal->b;
    if (first.value)
    {
        curve->span_q4[0] = first.adc_q4 - cal->zero_q4;
        curve->rise[0]    = first.value;
    }
    else if (channel == WM_CURRENT)
    {
        curve->span_q4[0] = WM_ADC_Q4_MAX - cal->zero_q4;
        curve->rise[0]    = NOMINAL_CURRENT_MA;
    }
    else
    {
        curve->span_q4[0] = NOMINAL_VOLTAGE_Q4;
        curve->rise[0]    = NOMINAL_VOLTAGE_MV;
    }

    bool both = cal->a.value && cal->b.value;
    if (both)
    {
        /* Each segment needs a positive change in both ADC counts (span) and
         * physical units (rise). Equal counts would also cause division by zero. */
        if (cal->b.adc_q4 <= cal->a.adc_q4 || cal->b.value <= cal->a.value)
        {
            return false;
        }
        curve->span_q4[1]   = cal->b.adc_q4 - cal->a.adc_q4;
        curve->rise[1]      = cal->b.value - cal->a.value;
        curve->slope_q32[1] = fixed_slope(curve->rise[1], curve->span_q4[1]);
    }
    curve->slope_q32[0] = fixed_slope(curve->rise[0], curve->span_q4[0]);

    /* Check extrapolation exactly before multiplying by any Q32 slope. */
    uint32_t remaining = WM_ADC_Q4_MAX - (both ? cal->a.adc_q4 : cal->zero_q4);
    uint32_t headroom  = UINT32_MAX - (both ? cal->a.value : 0U);
    return (uint64_t)remaining * curve->rise[both] <= (uint64_t)headroom * curve->span_q4[both];
}

static bool valid_reference(wm_reference_t point, uint16_t zero_q4)
{
    if (!point.value)
    {
        return point.adc_q4 == 0;
    }
    return point.adc_q4 > zero_q4 && point.adc_q4 <= WM_ADC_Q4_MAX;
}

static uint64_t fixed_slope(uint32_t rise, uint16_t span)
{
    /* With even spans, round the slope up so exact half-unit ties round
     * up. Other values are at least 1/span from a tie. Odd spans cannot
     * tie, so round to nearest for an error below 1/(2*span). Both bounds
     * follow from input distance and span each being below 2^16. */
    uint32_t bias = (span & 1U) ? span / 2U : span - 1U;
    return (((uint64_t)rise << 32) + bias) / span;
}
