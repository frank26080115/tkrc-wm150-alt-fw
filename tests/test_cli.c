/* Exercise command bindings through simulated USB packet RAM, real IRQ,
 * live runtime and LCD row transfers. Flash, GPIO and time are host-only. */

// -----------------------------------------------------------------------------
// Fixtures and declarations
// -----------------------------------------------------------------------------

#include "cli.h"
#include "lcd.h"
#include "middle/adc.h"
#include "middle/io_utils.h"
#include "middle/settings_flash.h"
#include "middle/usb_cdc.h"
#include "panel.h"
#include "runtime.h"
#include "sys_utils.h"
#include "version.h"

#include "cdc_acm_core.h"
#include "usbd_lld_core.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

uint32_t usb_registers[32], packet_ram[256], uid[3] = {1, 2, 3};
static unsigned resets, writes, now_us;
static char reply[4096];
static size_t reply_len;
static uint8_t pages[2][WM_SETTINGS_PAGE_SIZE];
static uint16_t scan[WM_RANK_COUNT] = {10, 1000, 200, 30, 2000};
static bool scanning, fail_write, fail_start, alternating;

void USBD_LP_CAN0_RX0_IRQHandler(void);
static void test_commands(void);
static void test_stalls(void);
static void test_lifecycle(void);
static void test_interruptions(void);
static void test_save_errors(void);
static void test_transport_handoff(void);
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
    puts("WM150 USB CDC, interactive controls and live settings tests passed");
    return 0;
}

static void test_commands(void)
{
    char expected[128];
    exchange("ver");
    exchange("sion\r\nversion\n");
    snprintf(expected, sizeof expected, "sion\r\n%s\r\n> version\r\n%s\r\n> ",
             firmware_version, firmware_version);
    assert(!strcmp(reply, expected));
    exchange("versiox\bn\r");
    assert(strstr(reply, firmware_version));
    exchange("\n");
    assert(!*reply);

    exchange("help\r");
    const char *bindings[] = {
        "version", "reboot", "layout", "layout_save", "calib_view", "calib_clear",
        "calib_volt_zero", "calib_volt_a", "calib_volt_b",
        "calib_curr_zero", "calib_curr_a", "calib_curr_b",
        "calib_cancel", "calib_save", "calib_destroy"
    };
    for (unsigned i = 0; i < sizeof bindings / sizeof bindings[0]; ++i)
    {
        assert(strstr(reply, bindings[i]));
    }
    assert(strstr(reply, "including layout\r\n> ") && reply_len < 1024);
    exchange("help calib_volt_a\r");
    assert(strstr(reply, "<mV>") && !strstr(reply, "calib_curr_a"));
    exchange("reboot --help\r");
    assert(!resets && strstr(reply, "Restart the meter"));

    const char *bad[] = {
        "help bad", "help version x", "r", "reboot extra", "version1", "version 1",
        "layout huge", "layout small large", "layout_save extra", "calib_view extra",
        "calib_curr_zero 0", "calib_volt_zero 1000", "calib_curr_a", "calib_curr_b 0",
        "calib_volt_a -200", "calib_volt_b 3.4", "calib_curr_b 400mA",
        "calib_curr_a 4294967296", "calib_curr_a 1 2", "calib_clear curr a b",
        "calib_clear wrong a", "calib_clear volt", "calib_clear volt c",
        "calib_destroy x", "calib_save x", "calib_cancel x"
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
    exchange("reboot\r\n");
    assert(resets == 1);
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
    assert(panel_pixels[0][200] == 0xFFFF);
    exchange("");
    assert(strstr(reply, "including layout\r\n> layout large\r\nOK active=large"));
    assert(usb_cdc_tx_ready());

    /* Exercise bounded output backpressure and physical wrap. */
    host_out(CDC_OUT_EP, "help\rhelp\rhelp\rhelp\r", 20, false);
    for (unsigned i = 0; i < 100; ++i)
    {
        step(false);
    }
    exchange("");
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

static void test_lifecycle(void)
{
    exchange("layout\r");
    assert(strstr(reply, "active=small pending=small saved=none"));
    exchange("calib_view\r");
    assert(strstr(reply, "curr nominal zero=-") && strstr(reply, "volt nominal zero=-"));
    assert(strstr(reply, "main=erased backup=erased"));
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
    panel_expect_text(4, 18, "25.00V", &wm_font_8x16, 4, 0xFFE0);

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
    assert(!s.store.committed.channel[WM_CURRENT].a.value && wm_session_calibration_dirty(&s));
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

// -----------------------------------------------------------------------------
// Loss of the terminal, failed operations and raw I/O handoff
// -----------------------------------------------------------------------------

static void test_interruptions(void)
{
    /* Forget the partial line, unread OUT packet and stalled IN packet. */
    exchange("reb");
    host_out(CDC_OUT_EP, "reboot\r", 7, false);
    open_port(false);
    open_port(true);
    exchange("oot\r");
    assert(resets == 1);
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
    /* Handoff leaves IN completion to the packet driver. No parser activity
     * or extra greeting is allowed even when the session changes. */
    host_out(CDC_OUT_EP, "help\rreboot\r", 12, false);
    step(false);
    assert(!usb_cdc_tx_ready());
    cli_detach();
    assert(host_in(EP_ID(CDC_IN_EP), reply) == 64);
    assert(host_in(EP_ID(CDC_IN_EP), reply) == 0);  /* SDK ZLP */
    assert(usb_cdc_tx_ready());
    open_port(false);
    open_port(true);
    assert(usb_cdc_new_session() && !usb_cdc_new_session());
    exchange("reboot\r");
    assert(!*reply && resets == 1);
    usb_cdc_discard_input();
    assert(usb_cdc_tx_ready());
    const uint8_t sample[] = {3, 1, 2};
    assert(usb_cdc_write(sample, 3) == 3 && !usb_cdc_tx_ready());
    assert(!usb_cdc_write(sample, 3));
    uint8_t packet[USB_CDC_PACKET_SIZE];
    host_out(CDC_OUT_EP, sample, 3, false);
    assert(usb_cdc_read(packet) == 3 && !memcmp(packet, sample, 3));
    assert(host_in(EP_ID(CDC_IN_EP), packet) == 3 && !memcmp(packet, sample, 3));
    assert(usb_cdc_tx_ready());
}

// -----------------------------------------------------------------------------
// Simulated board, application polling and CDC host
// -----------------------------------------------------------------------------

static void boot(void)
{
    memset(usb_registers, 0, sizeof usb_registers);
    memset(packet_ram, 0, sizeof packet_ram);
    scanning = false;
    reply_len = now_us = 0;
    panel_reset();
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
    for (unsigned i = 0; i < 100; ++i)
    {
        step(true);
    }
    reply[reply_len] = 0;
}

static void settle(void)
{
    for (unsigned i = 0; i < 1500 && snapshot().busy; ++i)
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
    now_us += WM_FULL_SCAN_US;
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
        runtime_scan_isr(scan, WM_RANK_COUNT);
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
    exchange("");
    assert(strcmp(reply, "> ") == 0);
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

void system_reset(void)
{
    ++resets;
}

// -----------------------------------------------------------------------------
// RAM settings pages and hardware substitutes
// -----------------------------------------------------------------------------

static uint8_t *page(uint32_t address)
{
    assert(address == WM_SETTINGS_MAIN_ADDRESS || address == WM_SETTINGS_BACKUP_ADDRESS);
    return pages[address == WM_SETTINGS_BACKUP_ADDRESS];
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

bool adc_start(bool fast)
{
    assert(!fast && !scanning);
    scanning = !fail_start;
    return scanning;
}

void adc_stop(void) { scanning = false; }
uint32_t get_tick_ms(void) { return now_us / 1000U; }
void sync_tick_ms(void) {}
void ppm_sample(uint16_t knob) { (void)knob; }
void ppm_fault(void) {}
void ppm_watchdog(void) {}
ppm_status_t ppm_status(void) { return (ppm_status_t){.active = true, .width_us = 1500}; }
void lcd_init(void) {}
void lcd_draw_splash(const wm_splash_asset_t *images, size_t count) { assert(count && images); }
void finish_splash(void) {}
void enable_startup_output(void) {}
void seed_ui_random(uint8_t seed) { (void)seed; }
uint32_t ui_random(void) { return 1; }
