/* Exercise command bindings through simulated USB packet RAM, real IRQ,
 * live runtime and LCD row transfers. Flash, GPIO and time are host-only. */

// -----------------------------------------------------------------------------
// Fixtures and declarations
// -----------------------------------------------------------------------------

#include "usb_cli/cli.h"
#include "screen/lcd.h"
#include "middle/adc.h"
#include "middle/io_utils.h"
#include "middle/settings_flash.h"
#include "middle/usb_cdc.h"
#include "panel.h"
#include "ppm/hardware.h"
#include "runtime.h"
#include "usb_cli/stream.h"
#include "sys_utils.h"
#include "version.h"
#include "wm_consts.h"

#include "cdc_acm_core.h"
#include "usbd_lld_core.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

uint32_t usb_registers[32], packet_ram[256], uid[3] = {1, 2, 3};
static unsigned resets, writes, now_us, origin_ms;
static bool reset_to_loader;
static char reply[50000];
static size_t reply_len;
static uint8_t pages[2][WM_SETTINGS_PAGE_SIZE];
static bool factory_present;
static uint16_t scan[WM_RANK_COUNT] = {10, 1000, 200, 30, 2000};
static uint16_t fast_block[WM_FAST_DMA_WORDS];
static unsigned fast_words, fast_pair_us;
static bool scanning, fast_table, fail_write, fail_start, alternating;

void USBD_LP_CAN0_RX0_IRQHandler(void);
static void test_commands(void);
static void test_pwm(void);
static void test_stalls(void);
static void test_lifecycle(void);
static void test_factory_current(void);
static void test_deferred_calibration(void);
static void test_zero_shift(void);
static void test_interruptions(void);
static void test_save_errors(void);
static void test_transport_handoff(void);
static void test_csv_cadence(void);
static void test_csv_windows(void);
static void test_stream_switches(void);
static void test_fast_usb(void);
static void test_multirate(void);
static void test_fast_rate(uint32_t requested);
static void test_fast_delivery(void);
static void test_fast_sessions(void);
static void check_session_boundary(void);
static void expect_fresh_batch(void);
static void expect_pair(unsigned index, unsigned voltage, unsigned current);
static void preset(const wm_settings_t *calibration);
static void set_scan(uint16_t voltage, uint16_t current);
static void send_line(const char *text);
static void drain(void);
static void boot(void);
static void enumerate(void);
static void setup(uint8_t type, uint8_t request, uint16_t value, uint16_t length);
static void host_out(unsigned ep, const void *data, size_t length, bool is_setup);
static size_t host_in(unsigned ep, void *buffer);
static void exchange(const char *text);
static void settle(void);
static void step(bool read_host);
static void open_port(bool open);
static wm_runtime_snapshot_t snapshot(void);
static wm_session_t settings(void);
static uint8_t *page(uint32_t address);

// -----------------------------------------------------------------------------
// Interactive commands
// -----------------------------------------------------------------------------

int main(void)
{
    memset(pages, 0xff, sizeof pages);
    boot();
    test_commands();
    test_stalls();
    test_lifecycle();
    test_interruptions();
    test_save_errors();
    test_transport_handoff();
    test_csv_cadence();
    test_csv_windows();
    test_stream_switches();
    const uint32_t rates[] = {0, 10000, 20000, 25000, 40000, 50000, 100000};
    for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; ++i)
    {
        test_fast_rate(rates[i]);
    }
    test_multirate();
    test_fast_usb();
    test_pwm();
    test_deferred_calibration();
    test_zero_shift();
    test_factory_current();
    puts("WM150 USB CDC, controls, live settings and streaming tests passed");
    return 0;
}

static void test_commands(void)
{
    char expected[128];
    exchange("ver");
    exchange("sion\r\nversion\n");
    snprintf(expected, sizeof expected,
             "sion\r\nToolkitRC WM150 Power Meter\r\n%s\r\n> "
             "version\r\nToolkitRC WM150 Power Meter\r\n%s\r\n> ",
             firmware_version, firmware_version);
    assert(!strcmp(reply, expected));
    exchange("versiox\bn\r");
    assert(strstr(reply, firmware_version));
    exchange("\n");
    assert(!*reply);

    exchange("help\r");
    const char *bindings[] = {
        "version", "reboot", "bootloader", "pwm", "layout", "layout_save", "calib_view", "calib_clear",
        "start_log", "end_log", "start_adc", "end_adc", "start_fast",
        "calib_volt_zero", "calib_volt_a", "calib_volt_b",
        "calib_curr_zero", "calib_curr_a", "calib_curr_b",
        "calib_volt_zero_shift", "calib_curr_zero_shift",
        "slow_sample", "calib_volt_a_set", "calib_volt_b_set", "calib_curr_a_set", "calib_curr_b_set",
        "calib_cancel", "calib_save", "calib_destroy"
    };
    for (unsigned i = 0; i < sizeof bindings / sizeof bindings[0]; ++i)
    {
        assert(strstr(reply, bindings[i]));
    }
    assert(strstr(reply, "including layout\r\n> ") && reply_len <= WM_REPLY_SPACE);
    exchange("help calib_volt_a\r");
    assert(strstr(reply, "<mV>") && !strstr(reply, "calib_curr_a"));
    exchange("reboot --help\r");
    assert(!resets && strstr(reply, "Restart the meter"));
    exchange("help bootloader\r");
    /* Match the two strings and read limit used by fw_update.py check_console(). */
    assert(!resets && reply_len <= 256 && strstr(reply, " * bootloader\r\n") && strstr(reply, "USB HID loader"));

    const char *bad[] = {
        "help bad", "help version x", "r", "reboot extra", "version1", "version 1",
        "bootloader extra", "bootloader1",
        "layout huge", "layout small large", "layout_save extra", "calib_view extra",
        "calib_curr_zero 0", "calib_volt_zero 1000", "calib_curr_a", "calib_curr_b 0",
        "calib_curr_zero_shift 0", "calib_volt_zero_shift 1", "calib_clear curr zero_shift",
        "calib_volt_a -200", "calib_volt_b 3.4", "calib_curr_b 400mA",
        "calib_curr_a 4294967296", "calib_curr_a 1 2", "calib_clear curr a b",
        "calib_clear wrong a", "calib_clear volt", "calib_clear volt c",
        "slow_sample 1", "calib_volt_a_set", "calib_volt_a_set 12000",
        "calib_curr_b_set 5000 190 1", "calib_curr_b_set 5000.1 190",
        "calib_curr_b_set 0 190", "calib_curr_b_set 4294967296 190",
        "calib_curr_b_set 5000 -190", "calib_curr_b_set 5000 190.",
        "calib_curr_b_set 5000 190.12345", "calib_curr_b_set 5000 190.25x",
        "calib_curr_b_set 5000 4095", "calib_curr_b_set 5000 4094.99",
        "calib_curr_b_set 5000 4294967486", "calib_curr_b_set 5000 100",
        "calib_curr_a_set 5000 150", "calib_volt_a_set 12000 18.375",
        "calib_destroy x", "calib_save x", "calib_cancel x",
        "start_log 20", "start_log 025", "start_log 50 100", "start_adc 25", "start_fast x",
        "start_fast 0", "start_fast -50000", "start_fast 050000", "start_fast 10",
        "start_fast 50000 10000", "start_fast 25000Hz", "start_fast 125000", "start_fast 200000",
        "start_fast 30000", "start_fast 4295017296", "start_fast1", "end_fast", "end_adc", "end_log"
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i)
    {
        snprintf(expected, sizeof expected, "%s\r", bad[i]);
        exchange(expected);
        assert(strstr(reply, "ERR ") && !snapshot().busy && !resets && !writes);
    }

    /* A clipped prefix or ignored NUL must not turn junk into a command. */
    exchange("reboot                                                        ");
    exchange("x\r");
    assert(strstr(reply, "ERR ") && !resets);
    const char malformed[] = "re\0boot\r";
    host_out(CDC_OUT_EP, malformed, sizeof malformed - 1, false);
    exchange("");
    assert(strstr(reply, "ERR ") && !resets);
    exchange("bootload");
    assert(!resets);
    exchange("er\r\n");
    assert(resets == 1 && reset_to_loader && !writes);
    exchange("reboot\r\n");
    assert(resets == 2 && !reset_to_loader && !writes);
}

static void test_pwm(void)
{
    preset(NULL);
    set_scan(1200, 819);
    boot();
    ppm_status_t initial = snapshot().pwm;
    exchange("pwm 1501\r");
    assert(!strcmp(reply, "pwm 1501\r\nOK\r\n> ") && snapshot().pwm.width_us == 1501);

    /* PB0 still appears in ADC diagnostics, but cannot change servo travel. */
    scan[WM_RANK_KNOB] = 4095;
    for (unsigned i = 0; i < 10000; ++i)
    {
        step(true);
    }
    assert(snapshot().pwm.high_q4 == initial.high_q4 && snapshot().pwm.width_us == 1501);
    exchange("layout_save\r");
    settle();
    assert(strstr(reply, "OK write=ok ADC=running") && snapshot().pwm.width_us == 1501);
    enumerate();
    exchange("start_adc\rpwm -1\rend_adc\r");
    assert(snapshot().stream == WM_INTERACTIVE && snapshot().pwm.width_us == 1501);

    const char *bad[] = {"pwm\r", "pwm 0\r", "pwm -0\r", "pwm 899\r", "pwm 2101\r",
                         "pwm 4294967295\r", "pwm 4294968796\r", "pwm -\r", "pwm -1x\r",
                         "pwm 1500 1600\r", "pwm 1500.5\r"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i)
    {
        exchange(bad[i]);
        assert(strstr(reply, "ERR ") && snapshot().pwm.width_us == 1501);
    }
    exchange("pwm -42\r");
    assert(!strcmp(reply, "pwm -42\r\nOK\r\n> ") && snapshot().pwm.width_us == 900);
    assert(snapshot().pwm.high_q4 > initial.high_q4);
    exchange("pwm 2100\r");
    assert(snapshot().pwm.width_us == 2100);
    runtime_adc_fault_isr();
    exchange("pwm 1500\r");
    assert(strstr(reply, "ERR ") && snapshot().pwm.fault && ppm_mock_low());
    exchange("pwm -1\r");
    assert(strstr(reply, "ERR ") && ppm_mock_low());

    set_scan(1200, 819);
    boot();
    assert(snapshot().pwm.width_us == initial.width_us);
    exchange("pwm 900\rstart_fast\rpwm -1\r");
    assert(snapshot().stream == WM_FAST && snapshot().pwm.width_us == 900);
}

static void test_stalls(void)
{
    /* Leave the first help packet unacknowledged and dispatch another
     * command. RX and drawing must continue while the IN endpoint stalls. */
    host_out(CDC_OUT_EP, "help\r", 5, false);
    step(false);
    assert(!usb_cdc_tx_ready());
    host_out(CDC_OUT_EP, "layout large\r", 13, false);
    step(false);
    assert(snapshot().large);
    wm_runtime_snapshot_t before = snapshot();
    unsigned rows = panel_rows;
    for (unsigned i = 0; i < 2500; ++i)
    {
        step(false);
    }
    assert(panel_rows > rows && snapshot().meter.history.writes >= before.meter.history.writes + 10);
    assert(snapshot().meter.charge_ma_us > before.meter.charge_ma_us);
    assert(panel_pixels[0][200] == 0xAD55);
    exchange("");
    assert(strstr(reply, "including layout\r\n> layout large\r\nOK active=large"));
    assert(usb_cdc_tx_ready());

    /* Exercise bounded output backpressure and physical wrap. */
    host_out(CDC_OUT_EP, "help\rhelp\rhelp\rhelp\r", 20, false);
    for (unsigned i = 0; i < 100; ++i)
    {
        step(false);
    }
    drain();
    const char *p = reply;
    for (unsigned i = 0; i < 4; ++i)
    {
        p = strstr(p, "including layout\r\n> ");
        assert(p);
        ++p;
    }
    exchange("layout small\r");
    assert(!snapshot().large);
}

// -----------------------------------------------------------------------------
// Independent layout and calibration lifecycle
// -----------------------------------------------------------------------------

#if WM_FAST_DUAL_ADC
static const char default_voltage[] = "volt measured zero=18.8125 A=1867.6875/24186mV B=-";
static const char default_current[] = "curr measured zero=99 A=116.6875/1000mA B=187.4375/5000mA";
#else
static const char default_voltage[] = "volt measured zero=18.375 A=1867.8125/24182mV B=-";
static const char default_current[] = "curr measured zero=99.8125 A=117.625/1000mA B=188.5625/5000mA";
#endif

static void test_lifecycle(void)
{
    exchange("layout\r");
    assert(strstr(reply, "active=small pending=small saved=none"));
    exchange("calib_view\r");
    assert(strstr(reply, default_voltage) && strstr(reply, default_current));
    wm_channel_cal_t initial_current = settings().working.channel[WM_CURRENT];
    assert(strstr(reply, "main=erased backup=erased"));
    assert(strstr(reply, "current_source=defaults"));
    exchange("layout large\r");
    assert(snapshot().large);
    exchange("layout random\r");
    assert(strstr(reply, "active=large pending=random saved=none"));
    exchange("layout knob\r");
    assert(strstr(reply, "active=large pending=knob saved=none"));

    scan[WM_RANK_CURRENT] = 100;
    alternating = true;
    exchange("calib_curr_zero\r");
    assert(snapshot().busy && !strstr(reply, "OK") && !strstr(reply, "> "));
    exchange("layout small\rcalib_save\rcalib_curr_a 1000\r");
    assert(strstr(reply, "ERR busy") && snapshot().large && !writes);
    settle();
    alternating = false;
    assert(strstr(reply, "OK curr zero ADC=100.5 value=0mA min=100 max=101"));

    exchange("calib_clear curr b\r");
    scan[WM_RANK_CURRENT] = 1100;
    exchange("calib_curr_a 5000\rver");
    settle();
    assert(strstr(reply, "ver\r\nOK curr a ADC=1100 value=5000mA"));
    assert(strstr(reply, "\r\n> ver"));
    exchange("sion\n");
    assert(strstr(reply, firmware_version));
    scan[WM_RANK_CURRENT] = 1600;
    exchange("calib_curr_b 10000\r");
    settle();
    assert(strstr(reply, "ADC=1600 value=10000mA"));
    uint32_t revision = snapshot().meter.revision;
    scan[WM_RANK_CURRENT] = 1099;
    exchange("calib_curr_b 10000\r");
    settle();
    assert(strstr(reply, "ERR capture") && snapshot().meter.revision == revision);
    scan[WM_RANK_VOLTAGE] = 0;
    exchange("calib_volt_zero\r");
    settle();
    scan[WM_RANK_VOLTAGE] = 1000;
    exchange("calib_volt_a 12000\r");
    settle();
    scan[WM_RANK_VOLTAGE] = 2000;
    exchange("calib_volt_b 25000\r");
    settle();
    assert(strstr(reply, "ADC=2000 value=25000mV"));
    exchange("calib_view\r");
    assert(strstr(reply, "calibration=unsaved"));
    assert(strstr(reply, "curr measured zero=100.5 A=1100/5000mA B=1600/10000mA"));
    assert(strstr(reply, "volt measured zero=0 A=1000/12000mV B=2000/25000mV"));

    /* The calibration preview is already live before either save.
     * Allow the filter, numeric latch and in-flight redraw to settle. */
    for (unsigned i = 0; i < 3600; ++i)
    {
        step(true);
    }
    panel_expect_roboto(38, PANEL_LARGE_BASELINE, "25.0", &wm_roboto_large, 0xFFE0);
    panel_expect_roboto(183, 18, "V", &wm_roboto_16, 0xFFE0);

    /* Hold the active display row while a real layout save waits. */
    panel_hold = true;
    for (unsigned i = 0; i < 1200 && !panel_busy; ++i)
    {
        step(false);
    }
    assert(panel_busy);
    exchange("layout_save\r");
    assert(snapshot().busy && !writes);
    uint32_t sequence = snapshot().meter.sequence;
    for (unsigned i = 0; i < 200; ++i)
    {
        step(true);
    }
    assert(!writes && snapshot().meter.sequence > sequence);
    panel_hold = false;
    settle();
    assert(writes == 2 && strstr(reply, "OK write=ok ADC=running"));
    wm_session_t s = settings();
    assert(s.store.committed.channel[WM_CURRENT].a.value == initial_current.a.value);
    assert(s.store.committed.channel[WM_CURRENT].a.adc_q4 == initial_current.a.adc_q4);
    assert(wm_session_calibration_dirty(&s));
    assert(wm_has_fast_calibration(&s.store.committed) == WM_FAST_DUAL_ADC);
    assert(s.working.fast[WM_CURRENT].has_zero && s.working.fast[WM_VOLTAGE].has_zero);
    assert(s.working.fast[WM_CURRENT].zero_q4[0] == 1608 && s.working.fast[WM_CURRENT].zero_q4[1] == 1608);
    assert(s.working.fast[WM_VOLTAGE].zero_q4[0] == 0 && s.working.fast[WM_VOLTAGE].b.value == 25000);
    assert(s.working.fast_dual == WM_FAST_DUAL_ADC);
    assert(s.store.committed.font_policy == WM_FONT_KNOB);
    exchange("layout small\r");
    exchange("calib_save\r");
    settle();
    assert(writes == 4 && !memcmp(pages[0], pages[1], sizeof pages[0]));
    exchange("layout\r");
    assert(strstr(reply, "active=small pending=small saved=knob"));
    exchange("calib_clear curr b\rcalib_clear curr a\rcalib_clear curr zero\r");
    exchange("calib_view\r");
    assert(strstr(reply, "curr nominal zero=- A=- B=-"));
    assert(!settings().working.fast[WM_CURRENT].has_zero && !settings().working.fast[WM_CURRENT].a.value);
    assert(!settings().working.fast[WM_CURRENT].b.value && settings().working.fast[WM_VOLTAGE].b.value);
    exchange("calib_cancel\r");
    assert(strstr(reply, "OK") && !snapshot().large);
    s = settings();
    assert(!wm_session_calibration_dirty(&s) && s.working.channel[WM_CURRENT].b.value == 10000);

    scan[WM_RANK_KNOB] = 2048;
    boot();
    exchange("layout\r");
    assert(strstr(reply, "active=large pending=knob saved=knob"));
    exchange("calib_view\r");
    assert(strstr(reply, "curr measured zero=100.5") && strstr(reply, "calibration=clean"));
    assert(strstr(reply, "10 kHz ") && strstr(reply, "100 kHz "));
    assert(settings().working.fast[WM_CURRENT].b.value == 10000);
    assert(settings().working.fast[WM_VOLTAGE].b.adc_q4[1] == 2000 * 16);
    exchange("calib_clear volt b\rcalib_save\r");
    settle();
    assert(writes == 6 && !settings().store.committed.channel[WM_VOLTAGE].b.value);
    exchange("calib_destroy\r");
    settle();
    assert(strstr(reply, "storage=destroyed") && writes == 8);
    exchange("layout_save\r");
    assert(strstr(reply, "ERR") && writes == 8);
    boot();
    assert(!snapshot().large && !settings().store.has_record && writes == 8);
}

static void test_factory_current(void)
{
    preset(NULL);
    factory_present = true;
    unsigned before = writes;
    boot();
    exchange("calib_view\r");
    assert(strstr(reply, "current_source=factory") && strstr(reply, "calibration=clean"));
    assert(strstr(reply, "curr measured zero=100 A=188.8125/5000mA B=277.5625/10000mA"));
    assert(strstr(reply, default_voltage));
    assert(writes == before);
    exchange("calib_clear curr b\rcalib_cancel\r");
    assert(settings().working.channel[WM_CURRENT].b.value == 10000);
    exchange("calib_save\r");
    settle();
    assert(writes == before + 2 && strstr(reply, "current_source=saved"));
    factory_present = false;
    boot();
    exchange("calib_view\r");
    assert(strstr(reply, "current_source=saved") && strstr(reply, "B=277.5625/10000mA"));
    factory_present = true;
    exchange("calib_destroy\r");
    settle();
    assert(strstr(reply, "Reboot to load factory current calibration"));
    boot();
    assert(settings().store.factory_current && writes == before + 4);
}

static void test_deferred_calibration(void)
{
    preset(NULL);
    set_scan(2000, 1000);
    boot();
    unsigned before = writes;
    send_line("slow_sample\r");
    drain();
    assert(snapshot().busy && !strcmp(reply, "slow_sample\r\n"));
    assert(!runtime_set_reference(WM_CURRENT, WM_POINT_A, (wm_reference_t){900, 1800}));
    assert(!runtime_start_stream(WM_LOG_CSV, 0));

    /* Change both inputs halfway through, crossing the current zero.
     * Averaging calibrated readings or using the LPF would give different values. */
    unsigned rows = panel_rows;
    set_scan(900, 90);
    for (unsigned i = 0; i < 9523; ++i)
    {
        if (i == 4762)
        {
            set_scan(901, 145);
        }
        step(false);
    }
    assert(settings().capture.state == WM_CAPTURE_RUNNING && settings().capture.count == 9523);
    step(false);
    assert(panel_rows > rows && snapshot().pwm.active);
    set_scan(1500, 300);
    exchange("");
    char expected[160];
    snprintf(expected, sizeof expected, "OK scans=9524\r\n"
             "volt ADC=900.5 value=11534mV min=900 max=901\r\n"
             "curr ADC=117.5 value=%umA min=90 max=145\r\n> ", WM_FAST_DUAL_ADC ? 1046U : 993U);
    assert(!strcmp(reply, expected));
    assert(!snapshot().busy && !snapshot().meter.revision && writes == before);

    exchange("calib_volt_a_set 12000 900.5\r");
    assert(strstr(reply, "OK volt a ADC=900.5 value=12000mV") && !snapshot().busy);
    exchange("calib_volt_b_set 24182 1867.8125\r");
    exchange("calib_curr_a_set 1000 117.5\r");
    exchange("calib_curr_b_set 5000 190.1\r");
    assert(strstr(reply, "OK curr b ADC=190.125 value=5000mA"));
    assert(snapshot().meter.revision == 4 && writes == before);
    exchange("calib_view\r");
    assert(strstr(reply, "calibration=unsaved"));
    assert(strstr(reply, "A=900.5/12000mV B=1867.8125/24182mV"));
    assert(strstr(reply, "A=117.5/1000mA B=190.125/5000mA"));
    exchange("calib_cancel\r");
    assert(!settings().working.channel[WM_VOLTAGE].b.value && writes == before);
    exchange("calib_curr_b_set 5000 190\rcalib_save\r");
    settle();
    boot();
    assert(settings().working.channel[WM_CURRENT].b.adc_q4 == 190 * 16 && writes == before + 2);

    set_scan(4095, 190);
    exchange("slow_sample\r");
    settle();
    assert(strstr(reply, "min=4095 max=4095 clipped\r\ncurr ADC=190 value=5000mA"));

    exchange("slow_sample\r");
    open_port(false);
    exchange("");
    assert(!snapshot().busy && !*reply);
    open_port(true);
    exchange("");
    exchange("slow_sample\r");
    runtime_adc_fault_isr();
    settle();
    assert(strstr(reply, "ERR slow_sample interrupted\r\n> ") && !snapshot().meter.revision);
}

static void test_zero_shift(void)
{
    preset(NULL);
    set_scan(15, 100);
    boot();
    unsigned before = writes;
    alternating = true;
    exchange("calib_curr_zero_shift\r");
    assert(snapshot().busy && !snapshot().meter.revision);
    settle();
    alternating = false;
    assert(strstr(reply, "OK curr zero_shift ADC=100.5 value=0mA min=100 max=101"));
    assert(strstr(reply, WM_FAST_DUAL_ADC ?
                  "curr measured zero=100.5 A=118.1875/1000mA B=188.9375/5000mA" :
                  "curr measured zero=100.5 A=118.3125/1000mA B=189.25/5000mA"));
    exchange("calib_volt_zero_shift\r");
    settle();
    assert(strstr(reply, WM_FAST_DUAL_ADC ?
                  "volt measured zero=15 A=1863.875/24186mV B=-" :
                  "volt measured zero=15 A=1864.4375/24182mV B=-"));
    wm_runtime_snapshot_t frame = snapshot();
    assert(frame.meter.revision == 2 && writes == before);
    assert(wm_convert_q4(&frame.meter.curves.channel[WM_CURRENT], WM_FAST_DUAL_ADC ? 3023 : 3028) == 5000);
    exchange("calib_cancel\r");
    exchange("calib_view\r");
    assert(strstr(reply, "calibration=clean") && strstr(reply, default_current));
}

// -----------------------------------------------------------------------------
// Loss of the terminal, failed operations and raw I/O handoff
// -----------------------------------------------------------------------------

static void test_interruptions(void)
{
    /* Forget the partial line, unread OUT packet and stalled IN packet. */
    unsigned before = resets;
    exchange("reb");
    host_out(CDC_OUT_EP, "reboot\r", 7, false);
    open_port(false);
    open_port(true);
    exchange("oot\r");
    assert(resets == before);
    host_out(CDC_OUT_EP, "help\r", 5, false);
    step(false);
    open_port(false);
    exchange("");
    assert(!usb_cdc_online() && !*reply);
    open_port(true);
    exchange("");
    assert(!strcmp(reply, "> "));

    exchange("calib_volt_a 12000\r");
    assert(snapshot().busy);
    open_port(false);
    exchange("");
    assert(!snapshot().busy && !snapshot().meter.revision && !*reply);
    /* A terminal that never asserts DTR may still send commands. */
    exchange("version\r");
    assert(strstr(reply, firmware_version));
    open_port(true);
    exchange("calib_curr_a 1000\r");
    assert(snapshot().busy);
    USBD_INTF = INTF_RSTIF;
    USBD_LP_CAN0_RX0_IRQHandler();
    assert(cli_session_changed());
    exchange("");
    assert(!snapshot().busy && !snapshot().meter.revision && !*reply);
    enumerate();
    exchange("calib_curr_a 1000\r");
    assert(snapshot().busy);
    setup(0x00, USB_SET_CONFIGURATION, 0, 0);
    assert(!host_in(0, reply));
    exchange("");
    assert(!snapshot().busy && !*reply);
    enumerate();

    exchange("calib_volt_zero\r");
    assert(snapshot().busy);
    USBD_INTF = INTF_SPSIF;
    USBD_LP_CAN0_RX0_IRQHandler();
    exchange("");
    assert(!snapshot().busy && !usb_cdc_online() && !*reply);
    USBD_INTF = INTF_WKUPIF;
    USBD_LP_CAN0_RX0_IRQHandler();
    exchange("");
    assert(usb_cdc_online() && !strcmp(reply, "> "));

    /* Drop DTR with a partial 10 kHz DMA block pending. The new
     * terminal must not receive a completion or inherit a busy request. */
    exchange("calib_volt_zero\r");
    for (unsigned i = 0; i < 1000 && !fast_table; ++i)
    {
        step(true);
    }
    assert(fast_table && !snapshot().pwm.active);
    step(true);
    open_port(false);
    exchange("");
    assert(!fast_table && !snapshot().busy && !snapshot().meter.revision && !*reply);
    assert(snapshot().pwm.active && !snapshot().pairs);
    open_port(true);
    exchange("version\r");
    assert(strstr(reply, firmware_version) && !strstr(reply, "capture"));

    scan[WM_RANK_CURRENT] = 4095;
    exchange("calib_curr_a 3000\r");
    settle();
    assert(strstr(reply, "ERR capture failed") && strstr(reply, "max=4095"));
    scan[WM_RANK_CURRENT] = 1000;
    exchange("calib_curr_a 1000\r");
    runtime_adc_fault_isr();
    settle();
    assert(strstr(reply, "ERR capture failed") && !snapshot().meter.revision);
}

static void test_save_errors(void)
{
    boot();
    fail_write = true;
    exchange("layout_save\r");
    settle();
    assert(strstr(reply, "ERR write=io-error ADC=running"));
    fail_write = false;
    fail_start = true;
    exchange("layout_save\r");
    settle();
    assert(strstr(reply, "ERR write=ok ADC=restart-failed"));
    fail_start = false;
    boot();
    assert(settings().store.has_record);
}

static void test_transport_handoff(void)
{
    unsigned before = resets;
    /* The driver owns the IN packet until completion, independently of OUT. */
    const uint8_t sample[] = {3, 1, 2};
    assert(usb_cdc_write(sample, 3) == 3 && !usb_cdc_tx_ready());
    assert(!usb_cdc_write(sample, 3));
    uint8_t packet[USB_CDC_PACKET_SIZE];
    host_out(CDC_OUT_EP, sample, 3, false);
    assert(usb_cdc_read(packet) == 3 && !memcmp(packet, sample, 3));
    assert(host_in(EP_ID(CDC_IN_EP), packet) == 3 && !memcmp(packet, sample, 3));
    assert(usb_cdc_tx_ready());

    /* Handoff while a long interactive response is already in flight. */
    send_line("help\rstart_fast\rreboot\r");
    assert(!usb_cdc_tx_ready());
    runtime_poll();
    assert(snapshot().stream == WM_FAST);
    assert(host_in(EP_ID(CDC_IN_EP), reply) == 64);
    assert(host_in(EP_ID(CDC_IN_EP), reply) == 0);  /* SDK ZLP */
    assert(usb_cdc_tx_ready());
    drain();
    assert(strstr(reply, "including layout\r\n> start_fast\r\nOK\r\n"));
    open_port(false);
    open_port(true);
    assert(usb_cdc_session_changed());
    send_line("reboot\r");
    assert(!usb_cdc_session_changed() && usb_cdc_tx_ready() && resets == before);
}

// -----------------------------------------------------------------------------
// CSV on a live meter, including timer wrap and host backpressure
// -----------------------------------------------------------------------------

static void test_csv_cadence(void)
{
    const char *starts[] = {"start_log 25\r", "start_log 50\n", "start_log\r", "start_adc\r"};
    const unsigned periods[] = {25, 50, 100, 100};
    wm_settings_t calibration = {.font_policy = WM_FONT_SMALL};
    calibration.channel[WM_VOLTAGE].a = (wm_reference_t){24000, 2400 * 16};
    calibration.channel[WM_CURRENT].a = (wm_reference_t){12000, 1200 * 16};
    preset(&calibration);
    origin_ms = UINT32_MAX - 5000U;
    for (unsigned run = 0; run < 4; ++run)
    {
        set_scan(2400, 1200);
        boot();
        send_line(starts[run]);
        drain();
        assert(strstr(reply, "\r\nOK\r\n") && !strstr(reply, "> "));
        reply_len = 0;
        uint32_t start = get_tick_ms(), fraction = now_us % 1000U;
        wm_snapshot_t before = snapshot().meter;
        unsigned scans = 0;
        while (get_tick_ms() - start < 10000U)
        {
            step(true);
            ++scans;
        }
        assert(get_tick_ms() < start && snapshot().meter.history.writes == before.history.writes + 400);
        size_t offset = 0;
        for (unsigned ms = periods[run]; ms <= 10000; ms += periods[run])
        {
            char expected[96];
            if (run == 3)
            {
                snprintf(expected, sizeof expected, "%u,10,2400,1200,30,1432\r\n", start + ms);
            }
            else
            {
                /* First scan on or after the deadline, including the boot
                 * scans in cumulative charge. 12 A gives 0.35 uAh per scan. */
                unsigned count = before.sequence + (ms * 1000U - fraction + 104U) / 105U;
                unsigned uah = (count * 35U + 50U) / 100U;
                unsigned mwh = (count * 84U + 5000U) / 10000U;  /* 288 W at 105 us */
                snprintf(expected, sizeof expected, "%u,24.00,12.00,24.00,24.00,12.00,12.00,%u.%03u,%u.%03u,%u\r\n",
                         start + ms, uah / 1000U, uah % 1000U,
                         mwh / 1000U, mwh % 1000U, snapshot().pwm.width_us);
            }
            assert(offset + strlen(expected) <= reply_len);
            assert(!memcmp(reply + offset, expected, strlen(expected)));
            offset += strlen(expected);
        }
        assert(offset == reply_len);
        /* Stop reading, move the knob and keep running for the balance
         * of 100,000 scans. 10.5 seconds of change must be exactly 35 mAh. */
        scan[WM_RANK_KNOB] = 4095;
        unsigned rows = panel_rows;
        for (; scans < 100000; ++scans)
        {
            step(false);
        }
        wm_runtime_snapshot_t after = snapshot();
        assert(after.meter.charge_ma_us - before.charge_ma_us == 35 * WM_MA_US_PER_MAH);
        assert(after.meter.history.writes == before.history.writes + 420);
        assert(after.pwm.active && after.pwm.width_us < 1100 && panel_rows > rows);
    }
}

static void test_csv_windows(void)
{
    wm_settings_t calibration = {.font_policy = WM_FONT_SMALL};
    calibration.channel[WM_VOLTAGE].a = (wm_reference_t){10000, 1000 * 16};
    calibration.channel[WM_CURRENT] = (wm_channel_cal_t){
        .has_zero = true, .zero_q4 = 100 * 16,
        .a = {5000, 1100 * 16}, .b = {10000, 1600 * 16}
    };
    preset(&calibration);
    set_scan(0, 100);
    boot();
    assert(runtime_set_pwm(1501));
    while (get_tick_ms() < 12200)
    {
        step(false);
    }
    send_line("start_log 100\r");
    /* Leave the OK packet in USB RAM while 510 of each sample arrive. */
    for (unsigned i = 0; i < 1020; ++i)
    {
        set_scan(i % 2 ? 2415 : 2400, i % 2 ? 1600 : 600);
        step(false);
    }
    assert(get_tick_ms() == 12307 && !usb_cdc_tx_ready());
    drain();
    assert(!strcmp(reply, "start_log 100\r\nOK\r\n12307,24.08,5.00,24.00,24.15,2.50,10.00,0.186,0.004,1501\r\n"));

    /* All samples after the swap are new, including one voltage impulse. */
    reply_len = 0;
    set_scan(2000, 100);
    step(true);
    set_scan(1000, 100);
    while (get_tick_ms() < 12407)
    {
        assert(!reply_len);
        step(true);
    }
    reply[reply_len] = 0;
    assert(!strcmp(reply, "12407,10.01,0.00,10.00,20.00,0.00,0.00,0.186,0.004,1501\r\n"));

    send_line("start_log 25\r");
    for (unsigned i = 0; i < 2500; ++i)
    {
        set_scan(i < 1250 ? 1800 : 2200, 1100);
        step(false);
    }
    uint32_t delayed = get_tick_ms();
    drain();
    char expected[128];
    snprintf(expected, sizeof expected, "OK\r\n%u,20.00,5.00,18.00,22.00,5.00,5.00,0.551,0.012,1501\r\n", delayed);
    assert(!strcmp(reply, expected));
    runtime_adc_fault_isr();
    reply_len = 0;
    while (get_tick_ms() - delayed < 25)
    {
        step(true);
    }
    assert(!reply_len && snapshot().pwm.fault);
    while (get_tick_ms() - delayed < 50)
    {
        step(true);
    }
    reply[reply_len] = 0;
    assert(strstr(reply, ",22.00,5.00,22.00,22.00,5.00,5.00,"));
    assert(strstr(reply, ",0\r\n"));
    exchange("end_log\r");
    assert(!strcmp(reply, "OK\r\n> "));

    /* Stop while the start acknowledgement is still in flight. */
    send_line("start_log 25\r");
    for (unsigned i = 0; i < 2500; ++i)
    {
        step(false);
    }
    send_line("end_log\r");
    drain();
    assert(!strcmp(reply, "start_log 25\r\nOK\r\nOK\r\n> "));
}

static void test_stream_switches(void)
{
    /* Exercise the nominal formulas with an explicitly cleared record. */
    preset(&(wm_settings_t){.font_policy = WM_FONT_SMALL});
    set_scan(1536, 819);
    boot();
    exchange("start_log 25\r\nstart_adc\nend_log\r");
    assert(!strcmp(reply, "start_log 25\r\nOK\r\nOK\r\n") && snapshot().stream == WM_ADC_CSV);
    unsigned prior_resets = resets, prior_writes = writes;
    send_line("bootloader\r");
    exchange("help\rcalib_destroy\rreboot\rstart_log 026\rend_adc x\rstart_fastX\r");
    assert(!reply_len && snapshot().stream == WM_ADC_CSV);
    send_line("start_fast 125000\rstart_fast 10000 x\rstart_fast 200000\r");
    step(true);
    step(true);
    assert(!reply_len && snapshot().stream == WM_ADC_CSV);
    const char bad[] = "start_fast\0\rstart_fast                                         ";
    host_out(CDC_OUT_EP, bad, sizeof bad - 1, false);
    exchange("");
    exchange("                         \rend_log\n");
    assert(!reply_len && snapshot().stream == WM_ADC_CSV);
    assert(prior_resets == resets && writes == prior_writes);

    /* No echo for a fragmented CSV command. Repeating start_adc resets
     * the deadline and a blocked reader gets the latest filtered sample. */
    exchange("start_");
    assert(!reply_len);
    send_line("adc\r");
    uint32_t start = get_tick_ms();
    set_scan(3072, 0);
    for (unsigned i = 0; i < 2999; ++i)
    {
        step(false);
    }
    /* After settling, one 105 us impulse through the 10 ms filters
     * moves voltage down by 32 counts and current up by 43 counts. */
    set_scan(0, 4095);
    step(false);
    assert(get_tick_ms() - start == 315);
    drain();
    char expected[96];
    snprintf(expected, sizeof expected, "OK\r\n%u,10,3040,43,30,1432\r\n", start + 315);
    assert(!strcmp(reply, expected));
    exchange("end_adc\r\nversion\r");
    assert(strstr(reply, "OK\r\n> version\r\n") && strstr(reply, firmware_version));

    /* Change formats with IN stalled. Unclosed raw data must disappear. */
    send_line("start_adc\r");
    send_line("start_log 25\r");
    send_line("start_log 50\r");
    send_line("end_adc\r");
    assert(snapshot().stream == WM_LOG_CSV);
    set_scan(1536, 819);
    drain();
    assert(!strcmp(reply, "start_adc\r\nOK\r\nOK\r\nOK\r\n"));
    start = get_tick_ms();
    reply_len = 0;
    while (get_tick_ms() - start < 50)
    {
        assert(!reply_len);
        step(true);
    }
    reply[reply_len] = 0;
    assert(strstr(reply, ",19.88,32.00,19.88,19.88,32.00,32.00,"));

    send_line("start_adc\r");
    send_line("start_fa");
    open_port(false);
    assert(!runtime_start_stream(WM_FAST, 0) && snapshot().stream == WM_ADC_CSV);
    open_port(true);
    exchange("st\r");
    assert(strstr(reply, "> st\r\nERR ") && snapshot().stream == WM_INTERACTIVE);
    send_line("start_log 25\r");
    enumerate();
    assert(snapshot().stream == WM_INTERACTIVE);
    send_line("start_adc\r");
    setup(0, USB_SET_CONFIGURATION, 1, 0); /* Host reselects active configuration. */
    assert(!host_in(0, reply));
    exchange("");
    assert(!strcmp(reply, "> ") && snapshot().stream == WM_INTERACTIVE);
    send_line("start_adc\r");
    setup(0, USB_SET_CONFIGURATION, 0, 0);
    assert(!host_in(0, reply));
    runtime_poll();
    assert(!usb_cdc_online() && snapshot().stream == WM_INTERACTIVE);
    enumerate();

    exchange("calib_curr_zero\rstart_fast\r");
    assert(strstr(reply, "ERR busy") && snapshot().stream == WM_INTERACTIVE);
    settle();
}

// -----------------------------------------------------------------------------
// Terminal mode through the real CDC endpoints and interrupt handlers
// -----------------------------------------------------------------------------

static void test_fast_rate(uint32_t requested)
{
    uint32_t rate = requested ? requested :
                    WM_FAST_200KHZ ? 200000U : WM_FAST_100KHZ ? 100000U : 50000U;
    char command[32] = "start_fast";
    if (requested)
    {
        snprintf(command, sizeof command, "start_fast %u", requested);
    }
    const char ignored[] = "reboot\rstart_adc\rstart_log 25\rend_fast\rhelp\rcalib_destroy\r";
    for (wm_stream_t from = WM_INTERACTIVE; from <= WM_ADC_CSV; ++from)
    {
        char expected[1536] = "";
        if (from == WM_LOG_CSV)
        {
            /* Synthetic limits force a row longer than one bulk packet. */
            wm_settings_t calibration = {.font_policy = WM_FONT_SMALL};
            calibration.channel[WM_CURRENT].a = (wm_reference_t){4000000000U, WM_ADC_Q4_MAX};
            calibration.channel[WM_VOLTAGE].a = (wm_reference_t){1000, WM_ADC_Q4_MAX};
            preset(&calibration);
            origin_ms = 4000000000U;
            set_scan(4095, 4095);
            boot();
            send_line("start_log 25\r");
            drain();
            uint32_t start = get_tick_ms();
            while (get_tick_ms() - start < 25)
            {
                step(false);
            }
            assert(!usb_cdc_tx_ready() && btable_ep[EP_ID(CDC_IN_EP)].tx_count == 64);
            unsigned mwh = (snapshot().meter.sequence * 350U + 1U) / 3U;  /* 4 MW */
            uint64_t uah = ((uint64_t)snapshot().meter.sequence * 4000000000U * 105 + 1800000) / 3600000;
            snprintf(expected, sizeof expected,
                     "%u,1.00,4000000.00,1.00,1.00,4000000.00,4000000.00,%u.%03u,%u.%03u,%u\r\nOK\r\n",
                     start + 25, (unsigned)(uah / 1000), (unsigned)(uah % 1000),
                     mwh / 1000U, mwh % 1000U, snapshot().pwm.width_us);
            assert(strlen(expected) > 68);
        }
        else
        {
            preset(from == WM_INTERACTIVE ? NULL : &(wm_settings_t){.font_policy = WM_FONT_SMALL});
            set_scan(2000, 100);
            boot();
            if (from == WM_ADC_CSV)
            {
                send_line("start_adc\r");
                snprintf(expected, sizeof expected, "start_adc\r\nOK\r\nOK\r\n");
            }
            else
            {
                snprintf(expected, sizeof expected, "%s\r\nOK\r\n", command);
            }
        }

        const bool dual_defaults = WM_FAST_DUAL_ADC && from == WM_INTERACTIVE;
        const char *empty_rates = "\"low\":[null,null,null],\"high\":[null,null,null]";
        size_t prefix = strlen(expected);
        snprintf(expected + prefix, sizeof expected - prefix,
                 "{\"format\":\"wm150-v1\",\"firmware\":\"%s\",\"rate_hz\":%u,"
                 "\"current_delay_ns\":%u,\"adc_bits\":12,\"bytes_per_pair\":4,"
                 "\"tags\":[\"V_lo6\",\"V_hi6\",\"I_lo6\",\"I_hi6\"],"
                 "\"voltage_mV\":%s,\"current_mA\":%s,"
                 "\"calibration\":{\"rates_hz\":[10000,100000],\"slow_scan_us\":105,"
                 "\"unsaved\":false,\"dual\":%s,\"fast_dual\":%s,"
                 "\"voltage_mV\":{\"slow\":%s,%s},"
                 "\"current_mA\":{\"slow\":%s,%s}}}\n",
                 firmware_version, rate, WM_FAST_DUAL_ADC ? 0U : rate == 100000U ? 4500U : 7000U,
                 dual_defaults ? "{\"source\":\"measured\",\"points\":[[18.8125,0],[1867.6875,24186]]}" :
                 from == WM_INTERACTIVE ? "{\"source\":\"measured\",\"points\":[[18.375,0],[1867.8125,24182]]}" :
                 from == WM_LOG_CSV ? "{\"source\":\"measured\",\"points\":[[0,0],[4095,1000]]}" :
                                      "{\"source\":\"nominal\",\"points\":[[0,0],[1536,19875]]}",
                 dual_defaults ? "{\"source\":\"measured\",\"points\":[[99,0],[116.6875,1000],[187.4375,5000]]}" :
                 from == WM_INTERACTIVE ? "{\"source\":\"measured\",\"points\":[[99.8125,0],[117.625,1000],[188.5625,5000]]}" :
                 from == WM_LOG_CSV ? "{\"source\":\"measured\",\"points\":[[0,0],[4095,4000000000]]}" :
                                      "{\"source\":\"nominal\",\"points\":[[0,0],[4095,160000]]}",
                 WM_FAST_DUAL_ADC ? "true" : "false", dual_defaults ? "true" : "false",
                 dual_defaults ? "[[18.8125,0],[1867.6875,24186],null]" :
                 from == WM_INTERACTIVE ? "[[18.375,0],[1867.8125,24182],null]" :
                 from == WM_LOG_CSV ? "[null,[4095,1000],null]" : "[null,null,null]",
                 dual_defaults ? "\"low\":[[2.0625,0],[1864.8125,24186],null],"
                                 "\"high\":[[20.375,0],[1848.4375,24186],null]" : empty_rates,
                 dual_defaults ? "[[99,0],[116.6875,1000],[187.4375,5000]]" :
                 from == WM_INTERACTIVE ? "[[99.8125,0],[117.625,1000],[188.5625,5000]]" :
                 from == WM_LOG_CSV ? "[null,[4095,4000000000],null]" : "[null,null,null]",
                 dual_defaults ? "\"low\":[[95.125,0],[113,1000],[184,5000]],"
                                 "\"high\":[[114,0],[131.375,1000],[200.75,5000]]" : empty_rates);
        assert(strlen(expected) - prefix + strlen("\r\nOK\r\n") <= WM_REPLY_SPACE);
        assert(snapshot().stream == from && snapshot().pwm.width_us == 1740);
        unsigned calls = resets, saved = writes;
        wm_runtime_snapshot_t prior = snapshot();
        char line[64];
        snprintf(line, sizeof line, "%s\r\nbootloader\rreboot\rstart_adc\rcalib_destroy\r", command);
        send_line(line);
        assert(snapshot().stream == WM_FAST && !fast_table && runtime_fast_hz() == rate);
        scan[WM_RANK_KNOB] = 4095;
        send_line(ignored);
        for (unsigned i = 0; i < 1000 && !fast_table; ++i)
        {
            step(false);
        }
        assert(fast_table && scanning && snapshot().ranks == 2 && !snapshot().pairs);
        assert(fast_pair_us * rate == 1000000U);
        panel_expect_fast();
        unsigned rows = panel_rows;
        drain();
        assert(!strcmp(reply, expected));
        send_line("bootloader\r");
        send_line(ignored);
        expect_fresh_batch();

        /* The partial block disappears on shutdown. A failed retry and
         * the next restart must leave the CLI, LCD and PB0 inactive. */
        reply_len = 0;
        scan[WM_RANK_VOLTAGE] = 0;
        scan[WM_RANK_CURRENT] = 4095;
        for (unsigned i = 0; i < 3; ++i)
        {
            step(true);
        }
        assert(!reply_len && fast_words == 6);
        runtime_adc_fault_isr();
        fail_start = true;
        send_line(ignored);
        for (unsigned i = 0; i < 11000U / fast_pair_us; ++i)
        {
            step(true);
        }
        assert(!reply_len && !fast_words && !scanning && snapshot().adc_faults == 2);
        fail_start = false;
        for (unsigned i = 0; i < 11000U / fast_pair_us && !scanning; ++i)
        {
            step(true);
        }
        assert(scanning && fast_table && !reply_len && fast_pair_us * rate == 1000000U);
        assert(runtime_fast_hz() == rate);
        send_line(ignored);
        expect_fresh_batch();
        if (from == WM_LOG_CSV)
        {
            test_fast_delivery();
        }
        test_fast_sessions();
        send_line(ignored);
        expect_fresh_batch();
        wm_runtime_snapshot_t after = snapshot();
        assert(resets == calls && writes == saved && !after.busy && !after.large);
        assert(after.stream == WM_FAST && after.pwm.active && after.pwm.width_us == 1740);
        assert(after.pwm.low_q4 == prior.pwm.low_q4 && after.pwm.high_q4 == prior.pwm.high_q4);
        assert(after.meter.sequence == prior.meter.sequence && panel_rows == rows);
        assert(after.meter.charge_ma_us == prior.meter.charge_ma_us);
        assert(after.meter.history.writes == prior.meter.history.writes);
        panel_expect_fast();
    }
}

static void capture_current_a(unsigned low, unsigned high)
{
    set_scan(4095, 160);
    exchange("calib_curr_a 2000\r");
    assert(snapshot().busy && !snapshot().pwm.active);
    for (unsigned i = 0; i < 1000 && !fast_table; ++i)
    {
        step(true);
    }
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        /* Rail samples just outside the integration window, including
         * the final partial block, must not contribute or fail capture. */
        unsigned skip = mode ? 1000 : 100;
        unsigned code = mode ? high : low;
        unsigned pairs = (11 * skip + 14) / 15 * 15;
        assert(fast_table && fast_pair_us == (mode ? 10U : 100U));
        for (unsigned i = 0; i < pairs; ++i)
        {
            scan[WM_RANK_CURRENT] = i < skip || i >= 11 * skip ? 4095 : code + (i & 1U);
            step(true);
        }
    }
    assert(scanning && !fast_table && !snapshot().pwm.active);
    set_scan(1200, 160);
    settle();
    assert(snapshot().pwm.active && !snapshot().pairs && !snapshot().dropped);
    assert(strstr(reply, "OK curr a ADC=160 value=2000mA"));
}

static void test_multirate(void)
{
    /* An incompatible bank can be inspected and saved across builds.
     * Only a successful direct capture starts a new bank. */
    wm_settings_t other = {.fast_dual = !WM_FAST_DUAL_ADC};
    other.fast[WM_VOLTAGE].a = (wm_fast_reference_t){1000, {101, 102}};
    preset(&other);
    set_scan(1200, 10);
    boot();
    exchange("calib_volt_a_set 12000 910\r");
    assert(settings().working.fast[WM_VOLTAGE].a.value == 1000);
    exchange("calib_curr_zero\r");
    settle();
    assert(settings().working.fast_dual == WM_FAST_DUAL_ADC);
    assert(!settings().working.fast[WM_VOLTAGE].a.value);
    capture_current_a(180, 201);
    assert(strstr(reply, "10kHz=180.5 100kHz=201.5"));
    exchange("calib_save\r");
    settle();
    boot();
    capture_current_a(182, 205);
    wm_session_t s = settings();
    assert(s.store.committed.channel[WM_CURRENT].a.adc_q4 == s.working.channel[WM_CURRENT].a.adc_q4);
    assert(wm_session_calibration_dirty(&s));
    exchange("calib_cancel\r");
    assert(settings().working.fast[WM_CURRENT].a.adc_q4[1] == 201 * 16 + 8);
    exchange("calib_curr_a_set 3000 190.125\r");
    set_scan(1200, 11);
    exchange("calib_curr_zero_shift\r");
    settle();
    assert(settings().working.channel[WM_CURRENT].a.value == 3000);
    assert(settings().working.fast[WM_CURRENT].a.value == 2000);
    exchange("calib_save\r");
    settle();
    boot();
    send_line("start_fast 40000\r");
    drain();
    assert(strstr(reply, "\"current_mA\":{\"slow\":[[11,0],[191.125,3000],null],"
                         "\"low\":[[10,0],[180.5,2000],null],"
                         "\"high\":[[10,0],[201.5,2000],null]}}}\n"));
    assert(reply_len <= WM_REPLY_SPACE);
}

static void test_fast_usb(void)
{
    /* Header reflects unsaved edits and fractional ADC coordinates. */
    wm_settings_t working = {.font_policy = WM_FONT_SMALL};
    working.channel[WM_CURRENT].has_zero = true;
    working.channel[WM_CURRENT].zero_q4 = 1608;
    working.channel[WM_CURRENT].a = (wm_reference_t){5000, 1100 * 16};
    preset(&working);
    set_scan(0, 1600);
    boot();
    exchange("calib_curr_b 10000\r");
    settle();
    send_line("start_fast\r");
    drain();
    assert(strstr(reply, "\"current_mA\":{\"source\":\"measured\","
                         "\"points\":[[100.5,0],[1100,5000],[1600,10000]]},"));
    assert(strstr(reply, "\"unsaved\":true,"));
    assert(strstr(reply, "\"low\":[null,null,[1600,10000]],\"high\":[null,null,[1600,10000]]}}}\n"));

    /* Reset the USB bus before the first OK has left the device. */
    preset(NULL);
    set_scan(0, 0);
    boot();
    runtime_adc_fault_isr();
    send_line("start_fast\nreboot\n");
    assert(!usb_cdc_tx_ready());
    enumerate();
    for (unsigned i = 0; i < 1000 && !fast_table; ++i)
    {
        step(true);
    }
    assert(fast_table && snapshot().pwm.fault && ppm_mock_low());
    expect_fresh_batch();
    scan[WM_RANK_KNOB] = 3686;
    boot();
    assert(!fast_table && snapshot().stream == WM_INTERACTIVE && snapshot().ranks == 5);
    assert(snapshot().pwm.width_us == 900 && !snapshot().pairs);
    exchange("version\r");
    assert(strstr(reply, firmware_version));
}

static void test_fast_delivery(void)
{
    uint32_t before = snapshot().pairs;
    unsigned start_us = now_us;
    reply_len = 0;
    unsigned packets = 0;
    for (unsigned i = 0; i < 12000; ++i)
    {
        scan[WM_RANK_VOLTAGE] = i % 2 ? 4095 : 0;
        scan[WM_RANK_CURRENT] = i == 3700 ? 4095 : (997 * i) % 4096;
        if (i == 20 || i == 21)
        {
            scan[WM_RANK_VOLTAGE] = i == 20 ? '\r' : '\n';
        }
        size_t previous = reply_len;
        step(true);
        if (reply_len != previous)
        {
            assert((i + 1U) % WM_FAST_BATCH_PAIRS == 0);
            assert(reply_len == previous + 60);
            ++packets;
        }
    }
    assert(packets == 800 && reply_len == 48000);
    assert(now_us - start_us == 12000U * fast_pair_us);
    assert(!snapshot().dropped && snapshot().pairs == before + 12000);
    for (unsigned i = 0; i < 12000; ++i)
    {
        unsigned voltage = i == 20 ? 13 : i == 21 ? 10 : (i & 1) * 4095;
        expect_pair(i, voltage, i == 3700 ? 4095 : (997 * i) & 4095);
    }

    /* The first 15 pairs are in packet RAM, 480 more fit in the ring. */
    for (unsigned i = 0; i < 540; ++i)
    {
        scan[WM_RANK_VOLTAGE] = i;
        scan[WM_RANK_CURRENT] = 4095 - i;
        step(false);
    }
    assert(snapshot().dropped == 45 && snapshot().pairs == before + 12540);
    drain();
    assert(reply_len == 495 * 4);
    for (unsigned i = 0; i < 495; ++i)
    {
        expect_pair(i, i, 4095 - i);
    }
    expect_fresh_batch();
}

static void test_fast_sessions(void)
{
    /* Re-selecting the current configuration also retires any old IN. */
    for (unsigned i = 0; i < 24; ++i)
    {
        step(false);
    }
    assert(!usb_cdc_tx_ready() && !runtime_fast_available() && fast_words == 18);
    setup(0, USB_SET_CONFIGURATION, 1, 0);
    assert(!host_in(0, reply));
    runtime_poll();
    assert(usb_cdc_tx_ready() && !runtime_fast_available());
    open_port(true);
    check_session_boundary();

    for (unsigned event = 0; event < 5; ++event)
    {
        scan[WM_RANK_VOLTAGE] = 0;
        scan[WM_RANK_CURRENT] = 4095;
        /* Leave stale data in both the USB peripheral and the ring. */
        for (unsigned i = 0; i < 30; ++i)
        {
            step(false);
        }
        assert(!usb_cdc_tx_ready() && runtime_fast_available() == 15);
        uint32_t discarded = snapshot().discarded;
        if (event < 2)
        {
            open_port(false);
        }
        else if (event == 2)
        {
            USBD_INTF = INTF_SPSIF;
            USBD_LP_CAN0_RX0_IRQHandler();
        }
        else if (event == 3)
        {
            setup(0, USB_SET_CONFIGURATION, 0, 0);
            assert(!host_in(0, reply));
        }
        else
        {
            USBD_INTF = INTF_RSTIF;
            USBD_LP_CAN0_RX0_IRQHandler();
        }
        runtime_poll();
        assert(!usb_cdc_online() && snapshot().discarded == discarded + 15);
        for (unsigned i = 0; i < 47; ++i)
        {
            step(false);
        }
        if (!event)
        {
            open_port(true);
        }
        else if (event == 1)
        {
            send_line("reboot\r");  /* OUT without DTR */
            open_port(true);
        }
        else if (event == 2)
        {
            USBD_INTF = INTF_WKUPIF;
            USBD_LP_CAN0_RX0_IRQHandler();
        }
        else
        {
            enumerate();
        }
        runtime_poll();
        /* Of 47 offline pairs, three blocks are accounted for and two
         * pairs are still in the DMA half that spans the session change. */
        assert(usb_cdc_tx_ready() && snapshot().discarded == discarded + 60);
        assert(fast_words == 4);
        assert(!runtime_fast_available() && snapshot().ranks == 2);
        check_session_boundary();
    }
}

static void check_session_boundary(void)
{
    wm_runtime_snapshot_t before = snapshot();
    scan[WM_RANK_VOLTAGE] = 123;
    scan[WM_RANK_CURRENT] = 456;
    reply_len = 0;
    /* Discard the entire mixed block, even the post-reconnect suffix. */
    unsigned remaining = (WM_FAST_DMA_WORDS - fast_words) / 2;
    for (unsigned i = 0; i < remaining; ++i)
    {
        step(true);
    }
    assert(!fast_words && !reply_len && !runtime_fast_available());
    assert(snapshot().pairs == before.pairs + WM_FAST_BATCH_PAIRS);
    assert(snapshot().discarded == before.discarded + WM_FAST_BATCH_PAIRS);
    expect_fresh_batch();
}

static void expect_fresh_batch(void)
{
    scan[WM_RANK_VOLTAGE] = 0xABC;
    scan[WM_RANK_CURRENT] = 0x123;
    reply_len = 0;
    for (unsigned i = 0; i < WM_FAST_BATCH_PAIRS; ++i)
    {
        assert(!reply_len);
        step(true);
    }
    assert(reply_len == 60);
    for (unsigned i = 0; i < 15; ++i)
    {
        expect_pair(i, 0xABC, 0x123);
    }
}

static void expect_pair(unsigned index, unsigned voltage, unsigned current)
{
    const uint8_t *p = (const uint8_t *)reply + 4 * index;
    assert(4 * index + 4 <= reply_len);
    for (unsigned i = 0; i < 4; ++i)
    {
        assert(p[i] / 64U == i);
    }
    assert((p[0] % 64U) + (p[1] % 64U) * 64U == voltage);
    assert((p[2] % 64U) + (p[3] % 64U) * 64U == current);
}

// -----------------------------------------------------------------------------
// Simulated acquisition and USB sessions
// -----------------------------------------------------------------------------

/* Simulate a reset following a previous calibration save or a chip erase. */
static void preset(const wm_settings_t *calibration)
{
    panel_reset();
    scanning = false;
    origin_ms = 0;
    memset(pages, 0xff, sizeof pages);
    if (calibration)
    {
        wm_store_t store;
        assert(wm_store_boot(&store) == WM_STORE_OK);
        assert(wm_store_save(&store, calibration) == WM_STORE_OK);
    }
}

static void set_scan(uint16_t voltage, uint16_t current)
{
    scan[WM_RANK_VOLTAGE] = voltage;
    scan[WM_RANK_CURRENT] = current;
    scan[WM_RANK_KNOB] = 1432;
}

static void send_line(const char *text)
{
    host_out(CDC_OUT_EP, text, strlen(text), false);
    runtime_poll();
}

/* Run foreground and IN completions between scans, including any ZLP. */
static void drain(void)
{
    reply_len = 0;
    /* Four queued help lists, each full packet followed by a ZLP. */
    unsigned packets = (WM_REPLY_SPACE + USB_CDC_PACKET_SIZE - 1U) / USB_CDC_PACKET_SIZE;
    for (unsigned i = 0; i < 4 * (2 * packets + 1) + 1; ++i)
    {
        runtime_poll();
        if ((USBD_EPxCS(EP_ID(CDC_IN_EP)) & EPxCS_TX_STA) != EPTX_VALID)
        {
            reply[reply_len] = 0;
            return;
        }
        assert(reply_len + USB_CDC_PACKET_SIZE < sizeof reply);
        reply_len += host_in(EP_ID(CDC_IN_EP), reply + reply_len);
    }
    assert(false);
}

static void boot(void)
{
    memset(usb_registers, 0, sizeof usb_registers);
    memset(packet_ram, 0, sizeof packet_ram);
    scanning = false;
    reply_len = now_us = 0;
    panel_reset();
    ppm_mock_reset();
    setup_pulse_timer0();
    runtime_boot();
    for (unsigned i = 0; i < 20000; ++i)
    {
        step(false);
    }
    assert(snapshot().ready && scanning && panel_rows);
    enumerate();
}

static void exchange(const char *text)
{
    if (*text)
    {
        host_out(CDC_OUT_EP, text, strlen(text), false);
    }
    reply_len = 0;
    for (unsigned i = 0; i < 160; ++i)
    {
        step(true);
    }
    reply[reply_len] = 0;
}

static void settle(void)
{
    for (unsigned i = 0; i < 20000 && snapshot().busy; ++i)
    {
        step(true);
    }
    assert(!snapshot().busy);
    for (unsigned i = 0; i < 16; ++i)
    {
        step(true);
    }
    reply[reply_len] = 0;
}

static void step(bool read_host)
{
    unsigned previous = get_tick_ms();
    unsigned duration = fast_table ? fast_pair_us : WM_FULL_SCAN_US;
    now_us += duration;
    ppm_mock_advance(duration);
    if (previous != get_tick_ms())
    {
        runtime_tick_isr(get_tick_ms());
    }
    if (scanning)
    {
        if (alternating)
        {
            scan[WM_RANK_CURRENT] ^= 1;
        }
        if (fast_table)
        {
            fast_block[fast_words++] = scan[WM_RANK_VOLTAGE];
            fast_block[fast_words++] = scan[WM_RANK_CURRENT];
            if (fast_words == WM_FAST_DMA_WORDS)
            {
                fast_words = 0;
                runtime_scan_isr(fast_block, WM_FAST_DMA_WORDS);
            }
        }
        else
        {
            runtime_scan_isr(scan, WM_RANK_COUNT);
        }
    }
    runtime_poll();
    if (read_host && (USBD_EPxCS(EP_ID(CDC_IN_EP)) & EPxCS_TX_STA) == EPTX_VALID)
    {
        assert(reply_len + USB_CDC_PACKET_SIZE < sizeof reply);
        reply_len += host_in(EP_ID(CDC_IN_EP), reply + reply_len);
    }
}

static wm_runtime_snapshot_t snapshot(void)
{
    wm_runtime_snapshot_t frame;
    runtime_snapshot(&frame);
    return frame;
}

static wm_session_t settings(void)
{
    wm_session_t s;
    runtime_session(&s);
    return s;
}

static void open_port(bool open)
{
    setup(0x21, SET_CONTROL_LINE_STATE, open, 0);
    assert(host_in(0, reply) == 0);
}

static void enumerate(void)
{
    uint8_t data[80];
    USBD_INTF = INTF_RSTIF;
    USBD_LP_CAN0_RX0_IRQHandler();
    assert(USBD_DADDR == DADDR_USBEN);

    setup(0x80, USB_GET_DESCRIPTOR, USB_DESCTYPE_DEV << 8, 64);
    assert(host_in(0, data) == 18 && data[4] == USB_CLASS_CDC);
    assert(data[5] == USB_CDC_SUBCLASS_ACM);
    host_out(0, NULL, 0, false);
    setup(0, USB_SET_ADDRESS, 5, 0);
    assert(host_in(0, data) == 0 && USBD_DADDR == (DADDR_USBEN | 5));

    setup(0x80, USB_GET_DESCRIPTOR, USB_DESCTYPE_CONFIG << 8, sizeof(data));
    assert(host_in(0, data) == 64);
    assert(host_in(0, data + 64) == 3);
    assert(data[2] == 67 && data[4] == 2 && data[14] == USB_CLASS_CDC);
    host_out(0, NULL, 0, false);
    setup(0, USB_SET_CONFIGURATION, 1, 0);
    assert(host_in(0, data) == 0);

    const uint8_t coding[] = {0x80, 0x25, 0, 0, 0, 0, 8};
    setup(0x21, SET_LINE_CODING, 0, sizeof(coding));
    host_out(0, coding, sizeof(coding), false);
    assert(host_in(0, data) == 0);
    setup(0xA1, GET_LINE_CODING, 0, sizeof(coding));
    assert(host_in(0, data) == sizeof(coding));
    assert(memcmp(coding, data, sizeof(coding)) == 0);
    host_out(0, NULL, 0, false);
    setup(0x21, SET_CONTROL_LINE_STATE, 1, 0);
    assert(host_in(0, data) == 0);
    if (snapshot().stream == WM_FAST)
    {
        runtime_poll();
        assert(usb_cdc_tx_ready());
    }
    else
    {
        exchange("");
        assert(strcmp(reply, "> ") == 0);
    }
}

static void setup(uint8_t type, uint8_t request, uint16_t value, uint16_t length)
{
    usb_req packet = {type, request, value, 0, length};
    host_out(0, &packet, sizeof(packet), true);
}

static void host_out(unsigned ep, const void *data, size_t length, bool is_setup)
{
    const uint8_t *bytes = data;
    assert(length <= 64 && (is_setup || (USBD_EPxCS(ep) & EPxCS_RX_STA) == EPRX_VALID));
    for (size_t i = 0; i < length; i += 2)
    {
        packet_ram[(btable_ep[ep].rx_addr + i) / 2] =
            bytes[i] | ((i + 1 < length ? bytes[i + 1] : 0xAAU) << 8);
    }
    btable_ep[ep].rx_count = (btable_ep[ep].rx_count & ~EPRCNT_CNT) | (uint32_t)length;
    USBD_EP_RX_STAT_SET(ep, EPRX_NAK);
    USBD_EPxCS(ep) &= ~EPxCS_SETUP;
    USBD_EPxCS(ep) |= EPxCS_RX_ST | (is_setup ? EPxCS_SETUP : 0U);
    USBD_INTF = INTF_STIF | INTF_DIR | ep;
    USBD_LP_CAN0_RX0_IRQHandler();
}

static size_t host_in(unsigned ep, void *buffer)
{
    uint8_t *bytes = buffer;
    size_t count = btable_ep[ep].tx_count;
    assert(count <= 64 && (USBD_EPxCS(ep) & EPxCS_TX_STA) == EPTX_VALID);
    for (size_t i = 0; i < count; ++i)
    {
        bytes[i] = (uint8_t)(packet_ram[(btable_ep[ep].tx_addr + i) / 2] >> (8 * (i & 1)));
    }
    USBD_EP_TX_STAT_SET(ep, EPTX_NAK);
    USBD_EPxCS(ep) |= EPxCS_TX_ST;
    USBD_INTF = INTF_STIF | ep;
    USBD_LP_CAN0_RX0_IRQHandler();
    return count;
}

void delay_ms(uint32_t milliseconds)
{
    (void)milliseconds;
}

void system_reset(bool enter_bootloader)
{
    ++resets;
    reset_to_loader = enter_bootloader;
}

// -----------------------------------------------------------------------------
// RAM settings pages and hardware substitutes
// -----------------------------------------------------------------------------

static uint8_t *page(uint32_t address)
{
    assert(address == WM_SETTINGS_MAIN_ADDRESS || address == WM_SETTINGS_BACKUP_ADDRESS);
    return pages[address == WM_SETTINGS_BACKUP_ADDRESS];
}

const uint8_t *wm_settings_factory_record(void)
{
    /* The flash driver has checked stage and board ID. Sums 6401, 12082,
     * 17763 with an upper span of 5681 and an intercept of -5633. */
    static const uint8_t record[60] = {
        [0] = 0x01, 0x19, [4] = 0x32, 0x2F, [12] = 0x63, 0x45,
        [28] = 0x31, 0x16, [36] = 0xFF, 0xE9, 0xFF, 0xFF
    };
    return factory_present ? record : NULL;
}

const uint8_t *wm_settings_flash_page(uint32_t address)
{
    return page(address);
}

bool wm_settings_flash_erase(uint32_t address)
{
    assert(!scanning && !panel_busy);
    ++writes;
    memset(page(address), 0xff, WM_SETTINGS_PAGE_SIZE);
    return true;
}

bool wm_settings_flash_write(uint32_t address, const uint8_t *data)
{
    wm_settings_flash_erase(address);
    if (fail_write)
    {
        return false;
    }
    memcpy(page(address), data, WM_SETTINGS_PAGE_SIZE);
    return true;
}

bool adc_start(uint32_t fast_hz)
{
    assert(!scanning);
    fast_words = 0;
    fast_table = fast_hz != 0;
    fast_pair_us = fast_hz ? 1000000U / fast_hz : 0;
    scanning = !fail_start;
    return scanning;
}

void adc_stop(void)
{
    fast_words = 0;
    scanning = false;
}

uint32_t get_tick_ms(void) { return origin_ms + now_us / 1000U; }
void sync_tick_ms(void) {}
void lcd_init(void) {}
void lcd_draw_splash(const wm_splash_asset_t *images, size_t count) { assert(count && images); }
void finish_splash(void) {}
void enable_startup_output(void) {}
void seed_ui_random(uint8_t seed) { (void)seed; }
uint32_t ui_random(void) { return 1; }
