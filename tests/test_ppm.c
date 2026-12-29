/* Drive the production PA8 servo code with simulated TIMER0 and GPIOA. */

#include "middle/ppm.h"
#include "ppm/hardware.h"

#include <assert.h>
#include <stdio.h>

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static void test_first_pulse(void);
static void test_release(void);
static void test_travel(void);
static void test_override(void);
static void test_pause(void);
static void test_hold_and_reboot(void);
static void test_shutdown(void);
static void boot(void);
static void check_off(bool fault);
static void check_fault_latched(void);
static void sweep(uint32_t low, uint32_t high);

// -----------------------------------------------------------------------------
// Servo behavior
// -----------------------------------------------------------------------------

int main(void)
{
    test_first_pulse();
    test_release();
    test_travel();
    test_override();
    test_pause();
    test_hold_and_reboot();
    test_shutdown();
    puts("WM150 servo output tests passed");
    return 0;
}

static void test_first_pulse(void)
{
    const uint16_t codes[] = {410, 2048, 3686};
    const uint16_t widths[] = {2100, 1500, 900};
    for (unsigned i = 0; i < 3; ++i)
    {
        boot();
        ppm_sample(codes[i] * 16U);
        assert(ppm_mock_starts == 1 && ppm_mock_first_compare == widths[i]);
        assert(TIMER_CTL0(TIMER0) == TIMER_CTL0_CEN && !ppm_mock_low());
        ppm_status_t state = ppm_status();
        assert(state.active && !state.fault && state.width_us == widths[i]);

        /* No forced update or counter restart for an ordinary change. */
        TIMER_SWEVG(TIMER0) = 0;
        TIMER_CNT(TIMER0) = 1234;
        ppm_sample(0);
        assert(TIMER_CH0CV(TIMER0) == 2100 && TIMER_CNT(TIMER0) == 1234);
        assert(TIMER_SWEVG(TIMER0) == 0 && ppm_mock_starts == 1);
    }
}

static void test_release(void)
{
    ppm_mock_reset();
    ppm_mock_external_high = true;
    setup_pulse_timer0();
    assert(ppm_mock_input() && !ppm_override(1500, 0));
    for (unsigned i = 0; i < 1000; ++i)
    {
        /* A periodic external pulse must restart the low interval. */
        ppm_mock_external_high = i < 400 || i % 190 == 0;
        ppm_sample(0);
        assert(!ppm_status().active && !ppm_status().fault && ppm_mock_input());
        assert(!ppm_status().width_us && !TIMER_CTL0(TIMER0));
    }
    ppm_mock_external_high = false;
    ppm_scan_gap();
    for (unsigned i = 0; i < 191; ++i)
    {
        ppm_sample(0);
    }
    assert(!ppm_mock_starts && !TIMER_CH0CV(TIMER0));
    ppm_sample(2048 * 16);
    assert(ppm_mock_first_compare == 1500 && ppm_status().low_q4 == 410 * 16);
    assert(ppm_status().active && !ppm_status().fault);

    ppm_mock_reset();
    ppm_mock_external_high = true;
    setup_pulse_timer0();
    ppm_fault();
    assert(ppm_mock_input() && ppm_status().fault);
    ppm_mock_external_high = false;
    for (unsigned i = 0; i < 300; ++i)
    {
        ppm_sample(0);
    }
    assert(ppm_mock_input() && !ppm_mock_starts && ppm_status().fault);
}

static void test_travel(void)
{
    boot();
    sweep(410 * 16, 3686 * 16);
    ppm_sample(123);
    ppm_sample(65001);
    sweep(123, 65001);
    ppm_sample(0);
    ppm_sample(WM_ADC_Q4_MAX);
    sweep(0, WM_ADC_Q4_MAX);
}

static void test_override(void)
{
    boot();
    assert(!ppm_override(1500, 0));
    ppm_sample(2048 * 16);
    TIMER_SWEVG(TIMER0) = 0;
    TIMER_CNT(TIMER0) = 1234;
    assert(ppm_override(1701, 0));
    ppm_sample(0);
    assert(TIMER_CH0CV(TIMER0) == 1701 && ppm_status().low_q4 == 410 * 16);
    assert(ppm_override(-1, 2048 * 16));
    assert(TIMER_CH0CV(TIMER0) == 1500);
    assert(TIMER_CNT(TIMER0) == 1234 && !TIMER_SWEVG(TIMER0) && ppm_mock_starts == 1);
    ppm_sample(0);
    assert(TIMER_CH0CV(TIMER0) == 2100);
}

static void test_pause(void)
{
    /* A partial PA8 release interval cannot straddle calibration. */
    boot();
    ppm_pause();
    for (unsigned i = 0; i < 300; ++i)
    {
        ppm_sample(0);
    }
    ppm_resume(0);
    for (unsigned i = 0; i < 191; ++i)
    {
        ppm_sample(0);
    }
    assert(ppm_mock_input() && !ppm_mock_starts);
    ppm_sample(123);
    assert(ppm_status().active && ppm_status().low_q4 == 123);

    /* Pause by changing only the shadow compare, even during a pulse. */
    TIMER_SWEVG(TIMER0) = 0;
    TIMER_CNT(TIMER0) = 1234;
    ppm_pause();
    ppm_sample(WM_ADC_Q4_MAX);
    assert(!ppm_override(1456, 0));
    assert(!ppm_status().active && !ppm_status().width_us && !ppm_status().fault);
    assert(!TIMER_CH0CV(TIMER0) && TIMER_CTL0(TIMER0) == TIMER_CTL0_CEN);
    ppm_mock_advance(100000);
    assert(ppm_status().high_q4 == 3686 * 16);
    ppm_resume(WM_ADC_Q4_MAX);
    assert(TIMER_CH0CV(TIMER0) == 900 && ppm_status().active);
    assert(ppm_status().high_q4 == WM_ADC_Q4_MAX && ppm_status().low_q4 == 123);
    assert(TIMER_CNT(TIMER0) == 1234 && !TIMER_SWEVG(TIMER0) && ppm_mock_starts == 1);

    assert(ppm_override(1701, 0));
    ppm_pause();
    assert(!TIMER_CH0CV(TIMER0) && !ppm_override(-1, 0));
    ppm_resume(0);
    assert(TIMER_CH0CV(TIMER0) == 1701);
    ppm_sample(0);
    assert(TIMER_CH0CV(TIMER0) == 1701 && ppm_status().low_q4 == 123);

    ppm_pause();
    ppm_fault();
    ppm_resume(0);
    check_fault_latched();
    boot();
    ppm_mock_external_high = true;
    ppm_fault();
    ppm_pause();
    ppm_resume(0);
    assert(ppm_mock_input() && !ppm_mock_starts && ppm_status().fault);
}

static void test_hold_and_reboot(void)
{
    boot();
    ppm_sample(1432 * 16);
    assert(ppm_status().width_us == 1740);
    TIMER_SWEVG(TIMER0) = 0;
    for (unsigned i = 0; i < 300; ++i)
    {
        /* Hardware holds the compare while PB0 sampling is suspended. */
        TIMER_CNT(TIMER0) = (TIMER_CNT(TIMER0) + 1000) % 20000;
        ppm_status_t state = ppm_status();
        assert(state.active && !state.fault && state.width_us == 1740);
        assert(state.low_q4 == 410 * 16 && state.high_q4 == 3686 * 16);
        assert(TIMER_CH0CV(TIMER0) == 1740 && TIMER_SWEVG(TIMER0) == 0);
    }
    boot();
    ppm_sample(0);
    assert(ppm_mock_first_compare == 2100 && ppm_status().low_q4 == 0);
    boot();
    ppm_sample(WM_ADC_Q4_MAX);
    assert(ppm_mock_first_compare == 900 && ppm_status().high_q4 == WM_ADC_Q4_MAX);
}

static void test_shutdown(void)
{
    boot();
    ppm_fault(); /* Startup failed before PA8 was qualified. */
    check_fault_latched();
    boot();
    ppm_mock_fail_start = true;
    ppm_sample(0);
    check_fault_latched();
    boot();
    ppm_sample(2048 * 16);
    ppm_fault(); /* Normal-mode DMA or scan deadline fault. */
    check_fault_latched();
    boot();
    ppm_sample(UINT16_MAX);
    check_fault_latched();
    boot();
    ppm_sample(410 * 16);
    assert(ppm_status().active && ppm_mock_first_compare == 2100);
}

// -----------------------------------------------------------------------------
// Boot and verification
// -----------------------------------------------------------------------------

static void boot(void)
{
    ppm_mock_reset();
    setup_pulse_timer0();
    check_off(false);
    assert(TIMER_PSC(TIMER0) == 71 && TIMER_CAR(TIMER0) == 19999);
    assert(TIMER_CHCTL0(TIMER0) == (TIMER_OC_MODE_PWM0 | TIMER_CHCTL0_CH0COMSEN));
    assert(!TIMER_CH0CV(TIMER0) && !TIMER_SWEVG(TIMER0) && !ppm_mock_starts);
    irq_mask = 1;
    assert(ppm_status().low_q4 == 410 * 16 && irq_mask == 1);
    irq_mask = 0;
    assert(ppm_status().high_q4 == 3686 * 16 && irq_mask == 0);
    /* The next scan spans 191 intervals of 105 us since the first low. */
    for (unsigned i = 0; i < 191; ++i)
    {
        ppm_sample(2048 * 16);
    }
    assert(ppm_mock_input() && !ppm_mock_starts);
}

static void check_off(bool fault)
{
    ppm_status_t state = ppm_status();
    assert(state.fault == fault && !state.active && state.width_us == 0);
    assert(!TIMER_CTL0(TIMER0) && !TIMER_CHCTL2(TIMER0) && !TIMER_CCHP(TIMER0));
    assert(ppm_mock_low());
}

static void check_fault_latched(void)
{
    check_off(true);
    uint32_t last_compare = TIMER_CH0CV(TIMER0);
    unsigned starts = ppm_mock_starts;
    ppm_sample(0);
    ppm_sample(WM_ADC_Q4_MAX);
    assert(ppm_mock_starts == starts && TIMER_CH0CV(TIMER0) == last_compare);
    check_off(true);
}

static void sweep(uint32_t low, uint32_t high)
{
    /* Independent 64-bit reference for all fractional positions, including
     * both deadbands and exact half-microsecond rounding ties. */
    int64_t span = high - low;
    int64_t range = 94 * span;
    for (uint32_t knob = low; knob <= high; ++knob)
    {
        int64_t travel = 100 * (knob - low) - 3 * span;
        travel = travel < 0 ? 0 : travel > range ? range : travel;
        int64_t expected = (2100 * range - 1200 * travel + range / 2) / range;
        ppm_sample(knob);
        ppm_status_t state = ppm_status();
        assert(state.active && !state.fault && state.width_us == expected);
        assert(state.low_q4 == low && state.high_q4 == high);
        assert(TIMER_CH0CV(TIMER0) == expected);
    }
}
