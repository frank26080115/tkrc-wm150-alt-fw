/* Drive the production PA8 servo code with simulated TIMER0 and GPIOA. */

#include "middle/ppm.h"
#include "ppm/hardware.h"

#include <assert.h>
#include <stdio.h>

// -----------------------------------------------------------------------------
// Function prototypes
// -----------------------------------------------------------------------------

static void test_first_pulse(void);
static void test_travel(void);
static void test_hold_and_reboot(void);
static void test_shutdown(void);
static void test_timer_watchdog(void);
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
    test_travel();
    test_hold_and_reboot();
    test_shutdown();
    test_timer_watchdog();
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

static void test_hold_and_reboot(void)
{
    boot();
    ppm_sample(1432 * 16);
    assert(ppm_status().width_us == 1740);
    TIMER_SWEVG(TIMER0) = 0;
    for (unsigned i = 0; i < 300; ++i)
    {
        /* Watchdog alone while PB0 sampling is intentionally suspended. */
        TIMER_CNT(TIMER0) = (TIMER_CNT(TIMER0) + 1000) % 20000;
        ppm_watchdog();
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
    ppm_fault(); /* Startup failed before the first scan. */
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

static void test_timer_watchdog(void)
{
    boot();
    ppm_sample(0);
    ppm_watchdog(); /* The counter may repeat once across a long pause. */
    TIMER_CNT(TIMER0) = 999;
    ppm_watchdog();
    ppm_watchdog();
    assert(ppm_status().active);
    ppm_sample(4095 * 16); /* Scans continue but the timer is stopped. */
    ppm_watchdog();
    check_fault_latched();

    volatile uint32_t *registers[] = {
        &TIMER_CTL0(TIMER0), &TIMER_CHCTL2(TIMER0), &TIMER_CCHP(TIMER0),
        &TIMER_CHCTL0(TIMER0), &TIMER_PSC(TIMER0), &TIMER_CAR(TIMER0)
    };
    for (unsigned i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i)
    {
        boot();
        ppm_sample(0);
        TIMER_CNT(TIMER0) = 999;
        *registers[i] = 0;
        ppm_watchdog();
        check_fault_latched();
    }
}

// -----------------------------------------------------------------------------
// Boot and verification
// -----------------------------------------------------------------------------

static void boot(void)
{
    ppm_mock_reset();
    setup_pulse_timer0();
    ppm_watchdog();
    check_off(false);
    assert(TIMER_PSC(TIMER0) == 71 && TIMER_CAR(TIMER0) == 19999);
    assert(TIMER_CHCTL0(TIMER0) == (TIMER_OC_MODE_PWM0 | TIMER_CHCTL0_CH0COMSEN));
    assert(!TIMER_CH0CV(TIMER0) && !TIMER_SWEVG(TIMER0) && !ppm_mock_starts);
    irq_mask = 1;
    assert(ppm_status().low_q4 == 410 * 16 && irq_mask == 1);
    irq_mask = 0;
    assert(ppm_status().high_q4 == 3686 * 16 && irq_mask == 0);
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
    ppm_watchdog();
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
