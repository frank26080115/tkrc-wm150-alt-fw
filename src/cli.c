/* Interactive WM150 console. Embedded CLI dispatches complete input lines.
 * Replies and runtime requests can outlive any individual USB transaction. */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "cli.h"

#include "middle/usb_cdc.h"
#include "runtime.h"
#include "stream.h"
#include "sys_utils.h"
#include "version.h"

#define EMBEDDED_CLI_IMPL
#include "embedded_cli.h"

#define LINE_MAX_BYTES  62U
#define CSV_REPLY_SPACE 512U   /* Reserve OK and the complete fast header even during CSV. */

typedef enum
{
    VERSION, REBOOT, BOOTLOADER, SET_PWM, LAYOUT, SAVE_LAYOUT, CAPTURE, CLEAR, VIEW, CANCEL, SAVE, DESTROY,
    START_LOG, END_LOG, START_ADC, END_ADC, START_FAST
} operation_t;

typedef struct
{
    const char *name;
    const char *help;
    operation_t op;
    wm_channel_t channel;
    wm_point_t point;
} command_t;

static const command_t commands[] = {
    {"version", "Show firmware version", VERSION, 0, 0},
    {"reboot", "Restart the meter", REBOOT, 0, 0},
    {"bootloader", "Restart in USB HID loader", BOOTLOADER, 0, 0},
    {"pwm", "<us> 900-2100, negative for knob", SET_PWM, 0, 0},
    {"start_log", "[25|50|100] Measurement CSV, ms", START_LOG, 0, 0},
    {"end_log", "Stop measurement CSV", END_LOG, 0, 0},
    {"start_adc", "ADC CSV, 100 ms", START_ADC, 0, 0},
    {"end_adc", "Stop ADC CSV", END_ADC, 0, 0},
    {"start_fast", "Raw pairs until MCU reset", START_FAST, 0, 0},
    {"layout", "[random|knob|small|large] Show or stage policy", LAYOUT, 0, 0},
    {"layout_save", "Save layout only", SAVE_LAYOUT, 0, 0},
    {"calib_volt_zero", "Capture zero voltage", CAPTURE, WM_VOLTAGE, WM_POINT_ZERO},
    {"calib_volt_a", "<mV> Capture voltage A", CAPTURE, WM_VOLTAGE, WM_POINT_A},
    {"calib_volt_b", "<mV> Capture voltage B", CAPTURE, WM_VOLTAGE, WM_POINT_B},
    {"calib_curr_zero", "Capture zero current", CAPTURE, WM_CURRENT, WM_POINT_ZERO},
    {"calib_curr_a", "<mA> Capture current A", CAPTURE, WM_CURRENT, WM_POINT_A},
    {"calib_curr_b", "<mA> Capture current B", CAPTURE, WM_CURRENT, WM_POINT_B},
    {"calib_clear", "<volt|curr> <zero|a|b> Remove a point", CLEAR, 0, 0},
    {"calib_view", "Show calibration and storage health", VIEW, 0, 0},
    {"calib_cancel", "Undo calibration edits", CANCEL, 0, 0},
    {"calib_save", "Save calibration only", SAVE, 0, 0},
    {"calib_destroy", "Erase both settings pages including layout", DESTROY, 0, 0}
};

#define COMMAND_COUNT (sizeof commands / sizeof commands[0])

static const char *const policies[] = {"random", "knob", "small", "large"};
static const char *const points[] = {"zero", "a", "b"};
static const char *const units[] = {[WM_VOLTAGE] = "mV", [WM_CURRENT] = "mA"};
static const char *const pages[] = {"erased", "invalid", "valid", "newer"};
static const char *const health[] = {
    "ok", "corrupt", "conflict", "newer", "degraded", "io-error", "invalid", "destroyed", "busy"
};

// -----------------------------------------------------------------------------
// State and function prototypes
// -----------------------------------------------------------------------------

static EmbeddedCli *console;
static CLI_UINT storage[BYTES_TO_CLI_UINTS(1280)];
static uint8_t input[USB_CDC_PACKET_SIZE];
static size_t input_pos, input_len;
static char line[LINE_MAX_BYTES + 1];
static unsigned used;
static bool invalid, after_cr, feeding, pending, detached;

static void service_session(void);
static void start_console(void);
static void reset_buffers(void);
static void receive_byte(uint8_t c);
static void dispatch_line(void);
static void csv_command(char *s);
static bool select_stream(operation_t op, const char *args);
static bool valid_help(const char *text);
static void command(EmbeddedCli *cli, char *args, void *context);
static void unknown(EmbeddedCli *cli, CliCommand *cmd);
static void set_layout(const char *args);
static bool clear_point(char *args);
static void show_calibration(void);
static void fast_header(void);
static void fast_curve(const wm_session_t *s, wm_channel_t channel);
static void show_channel(wm_channel_t channel, const wm_channel_cal_t *cal);
static void show_storage(const wm_store_t *store);
static void finish_request(void);
static bool positive_decimal(const char *args, uint32_t *value);
static void adc_code(uint32_t q4);
static void number(uint32_t n);
static void text(const char *s);
static void write_char(EmbeddedCli *cli, char c);

// -----------------------------------------------------------------------------
// Independent session, RX and TX service
// -----------------------------------------------------------------------------

void cli_init(void)
{
    detached = false;
    reset_buffers();
    stream_reset();
    usb_cdc_init();
}

void cli_process(void)
{
    if (detached)
    {
        return;
    }
    service_session();
    if (!console)
    {
        return;
    }

    if (pending && stream_space() >= WM_REPLY_SPACE)
    {
        finish_request();
    }

    /* Process at most one complete command per call. Reserve room for
     * the entire largest response before accepting its terminator.
     * An IN transfer in flight does not prevent servicing OUT. */
    if (input_pos == input_len)
    {
        input_pos = 0;
        input_len = usb_cdc_read(input);
    }
    unsigned reserve = runtime_stream() == WM_INTERACTIVE ? WM_REPLY_SPACE : CSV_REPLY_SPACE;
    while (input_pos < input_len && stream_space() >= reserve &&
           !cli_session_changed())
    {
        uint8_t c = input[input_pos++];
        receive_byte(c);
        if (detached || c == '\r' || c == '\n')
        {
            break;
        }
    }

    stream_poll();
}

static void service_session(void)
{
    if (!usb_cdc_new_session())
    {
        return;
    }

    /* Discard both pending text and any completion addressed to the old
     * terminal. A disconnect alone must abort capture before publication. */
    runtime_session_lost();
    wm_completion_t abandoned;
    runtime_take_completion(&abandoned);
    reset_buffers();
    stream_reset();
    if (usb_cdc_online())
    {
        start_console();
    }
}

bool cli_session_changed(void)
{
    return usb_cdc_session_changed();
}

void cli_detach(void)
{
    detached = true;
    reset_buffers();
    usb_cdc_discard_input();
}

static void reset_buffers(void)
{
    console = NULL;
    input_pos = input_len = 0;
    used = 0;
    invalid = after_cr = feeding = pending = false;
}

static void start_console(void)
{
    EmbeddedCliConfig config = {
        .invitation = "",   /* Defer the prompt until asynchronous work finishes. */
        .rxBufferSize = 8,
        .cmdBufferSize = LINE_MAX_BYTES + 2,
        .historyBufferSize = 96,
        .maxBindingCount = COMMAND_COUNT,
        .cliBuffer = storage,
        .cliBufferSize = sizeof storage,
        .enableAutoComplete = false
    };
    console = embeddedCliNew(&config);
    if (!console)
    {
        return;
    }
    for (unsigned i = 0; i < COMMAND_COUNT; ++i)
    {
        CliCommandBinding binding = {
            .name = commands[i].name, .help = commands[i].help,
            .context = (void *)&commands[i], .binding = command
        };
        if (!embeddedCliAddBinding(console, binding))
        {
            console = NULL;
            return;
        }
    }
    console->writeChar = write_char;
    console->onCommand = unknown;
    embeddedCliProcess(console);
    text("> ");
}

// -----------------------------------------------------------------------------
// Line discipline
// -----------------------------------------------------------------------------

static void receive_byte(uint8_t c)
{
    bool skip = after_cr && c == '\n';
    after_cr = c == '\r';
    if (skip)
    {
        return;
    }
    if (c == '\r' || c == '\n')
    {
        dispatch_line();
        used = 0;
        invalid = false;
        if (!pending && !detached && runtime_stream() == WM_INTERACTIVE)
        {
            text("> ");
        }
    }
    else if (!invalid)
    {
        if (c == '\b' || c == 127U)
        {
            if (used)
            {
                --used;
                if (runtime_stream() == WM_INTERACTIVE)
                {
                    text("\b \b");
                }
            }
        }
        else if (c < 32U || c > 126U || used == LINE_MAX_BYTES)
        {
            /* Never execute a truncated prefix, including after a NUL. */
            invalid = true;
        }
        else
        {
            line[used++] = (char)c;
            if (runtime_stream() == WM_INTERACTIVE)
            {
                write_char(console, (char)c);
            }
        }
    }
}

static void dispatch_line(void)
{
    while (used && line[used - 1] == ' ')
    {
        --used;
    }
    line[used] = '\0';
    if (runtime_stream() != WM_INTERACTIVE)
    {
        if (!invalid)
        {
            csv_command(line);
        }
        return;
    }
    if (invalid || !valid_help(line))
    {
        text("\r\nERR invalid line or help topic\r\n");
        return;
    }
    if (pending)
    {
        text("\r\nERR busy\r\n");
        return;
    }

    /* The collector has already echoed the editable text. Deliver exactly
     * one checked line and let Embedded CLI produce the CRLF and reply. */
    feeding = true;
    for (unsigned i = 0; i < used; ++i)
    {
        embeddedCliReceiveChar(console, line[i]);
        embeddedCliProcess(console);
    }
    feeding = false;
    if (!cli_session_changed())
    {
        embeddedCliReceiveChar(console, '\r');
        embeddedCliProcess(console);
    }
}

/* In CSV mode bypass all interactive bindings, including help and reboot.
 * Only a complete, valid stream command may add bytes to the output. */
static void csv_command(char *s)
{
    s += strspn(s, " ");
    char *args = strchr(s, ' ');
    if (args)
    {
        *args++ = '\0';
        args += strspn(args, " ");
    }
    for (unsigned i = 0; i < COMMAND_COUNT; ++i)
    {
        if (!strcmp(s, commands[i].name))
        {
            select_stream(commands[i].op, args);
            return;
        }
    }
}

static bool select_stream(operation_t op, const char *args)
{
    if (args && op != START_LOG)
    {
        return false;
    }
    wm_stream_t mode;
    unsigned period = 100;
    switch (op)
    {
    case END_LOG:
    case END_ADC:
        if (!runtime_stop_stream(op == END_LOG ? WM_LOG_CSV : WM_ADC_CSV))
        {
            return false;
        }
        text("OK\r\n");
        return true;
    case START_LOG:
        mode = WM_LOG_CSV;
        if (args && !strcmp(args, "25"))
        {
            period = 25;
        }
        else if (args && !strcmp(args, "50"))
        {
            period = 50;
        }
        else if (args && strcmp(args, "100"))
        {
            return false;
        }
        break;
    case START_ADC:
        mode = WM_ADC_CSV;
        break;
    case START_FAST:
        mode = WM_FAST;
        break;
    default:
        return false;
    }

    if (!stream_start(mode, period))
    {
        return false;
    }
    text("OK\r\n");
    if (mode == WM_FAST)
    {
        fast_header();
        cli_detach();
    }
    return true;
}

static bool valid_help(const char *s)
{
    /* Embedded CLI's built-in help otherwise emits a prose error without
     * the interactive ERR prefix. Restrict it to one exact binding name. */
    s += strspn(s, " ");
    if (strncmp(s, "help ", 5))
    {
        return true;
    }
    s += 5;
    s += strspn(s, " ");
    for (unsigned i = 0; i < COMMAND_COUNT; ++i)
    {
        if (!strcmp(s, commands[i].name))
        {
            return true;
        }
    }
    return !strcmp(s, "help") || !strcmp(s, "-h") || !strcmp(s, "--help");
}

// -----------------------------------------------------------------------------
// Command bindings
// -----------------------------------------------------------------------------

static void command(EmbeddedCli *cli, char *args, void *context)
{
    (void)cli;
    const command_t *cmd = context;
    if (cli_session_changed())
    {
        return;
    }
    if (args && cmd->op != LAYOUT && cmd->op != CAPTURE && cmd->op != CLEAR &&
        cmd->op != START_LOG && cmd->op != SET_PWM)
    {
        text("ERR no arguments expected\r\n");
        return;
    }

    uint32_t value = 0;
    switch (cmd->op)
    {
    case START_LOG:
    case END_LOG:
    case START_ADC:
    case END_ADC:
    case START_FAST:
        if (!select_stream(cmd->op, args))
        {
            text(cmd->op == START_LOG ? "ERR expected 25|50|100 ms\r\n" :
                 "ERR stream unavailable\r\n");
        }
        return;
    case VERSION:
        text(firmware_version);
        text("\r\n");
        return;
    case REBOOT:
    case BOOTLOADER:
        system_reset(cmd->op == BOOTLOADER);
        return;
    case SET_PWM:
    {
        bool negative = args && *args == '-';
        if (!positive_decimal(negative ? args + 1 : args, &value) || (!negative && value > INT32_MAX))
        {
            text("ERR expected 900-2100 us or a negative integer\r\n");
            return;
        }
        text(runtime_set_pwm(negative ? -1 : (int32_t)value) ? "OK\r\n" :
             "ERR PWM unavailable or outside 900-2100 us\r\n");
        return;
    }
    case LAYOUT:
        set_layout(args);
        return;
    case VIEW:
        show_calibration();
        return;
    case CLEAR:
        text(clear_point(args) ? "OK\r\n" : "ERR cannot clear point, use volt|curr zero|a|b\r\n");
        return;
    case CANCEL:
        text(runtime_cancel() ? "OK\r\n" : "ERR cannot restore calibration\r\n");
        return;
    case CAPTURE:
        if (cmd->point == WM_POINT_ZERO ? args != NULL : !positive_decimal(args, &value))
        {
            text(cmd->point == WM_POINT_ZERO ? "ERR no arguments expected\r\n" :
                 "ERR expected positive decimal integer\r\n");
            return;
        }
        pending = runtime_capture(cmd->channel, cmd->point, value);
        break;
    case SAVE_LAYOUT:
        pending = runtime_save(WM_SAVE_LAYOUT);
        break;
    case SAVE:
        pending = runtime_save(WM_SAVE_CALIBRATION);
        break;
    case DESTROY:
        pending = runtime_save(WM_DESTROY_SETTINGS);
        break;
    }
    if (!pending)
    {
        text("ERR unavailable, check ADC and storage\r\n");
    }
}

static void unknown(EmbeddedCli *cli, CliCommand *cmd)
{
    (void)cli;
    (void)cmd;
    text("ERR unknown command, try help\r\n");
}

static void set_layout(const char *args)
{
    if (args)
    {
        unsigned policy = 0;
        while (policy <= WM_FONT_LARGE && strcmp(args, policies[policy]))
        {
            ++policy;
        }
        if (policy > WM_FONT_LARGE)
        {
            text("ERR expected random|knob|small|large\r\n");
            return;
        }
        if (!runtime_layout((wm_font_policy_t)policy))
        {
            text("ERR cannot change layout\r\n");
            return;
        }
    }
    wm_runtime_snapshot_t frame;
    wm_session_t s;
    runtime_snapshot(&frame);
    runtime_session(&s);
    text(frame.large ? "OK active=large pending=" : "OK active=small pending=");
    text(policies[s.working.font_policy]);
    text(" saved=");
    text(s.store.has_record ? policies[s.store.committed.font_policy] : "none");
    text("\r\n");
}

static bool clear_point(char *args)
{
    if (!args || strpbrk(args, "\\\""))
    {
        return false;
    }
    embeddedCliTokenizeArgs(args);
    if (embeddedCliGetTokenCount(args) != 2)
    {
        return false;
    }
    const char *name = embeddedCliGetToken(args, 1);
    const char *point = embeddedCliGetToken(args, 2);
    if (strcmp(name, "volt") && strcmp(name, "curr"))
    {
        return false;
    }
    for (unsigned i = 0; i <= WM_POINT_B; ++i)
    {
        if (!strcmp(point, points[i]))
        {
            return runtime_clear(!strcmp(name, "volt") ? WM_VOLTAGE : WM_CURRENT, (wm_point_t)i);
        }
    }
    return false;
}

// -----------------------------------------------------------------------------
// Reports and completion events
// -----------------------------------------------------------------------------

/* Queue one JSON line before detaching. The first byte after LF is binary.
 * Only fixed ASCII keys, the version token and decimal numbers go on wire. */
static void fast_header(void)
{
    wm_session_t s;
    runtime_session(&s);
    text("{\"format\":\"wm150-v1\",\"firmware\":\"");
    text(firmware_version);
    text("\",\"rate_hz\":");
    number(1000000U / WM_FAST_PAIR_US);
    text(",\"current_delay_ns\":");
    number(WM_FAST_100KHZ ? 4500U : 7000U);
    text(",\"adc_bits\":12,\"bytes_per_pair\":4,\"tags\":[\"V_lo6\",\"V_hi6\",\"I_lo6\",\"I_hi6\"]");
    text(",\"voltage_mV\":");
    fast_curve(&s, WM_VOLTAGE);
    text(",\"current_mA\":");
    fast_curve(&s, WM_CURRENT);
    text("}\n");
}

/* Export the effective curve, including nominal fallbacks and unsaved edits.
 * A nominal voltage slope anchor can extend beyond the ADC range. */
static void fast_curve(const wm_session_t *s, wm_channel_t channel)
{
    const wm_channel_cal_t *cal = &s->working.channel[channel];
    const wm_curve_t *curve = &s->curves.channel[channel];
    uint32_t x = curve->zero_q4, y = 0;
    text("{\"source\":\"");
    text(cal->a.value || cal->b.value ? "measured" : "nominal");
    text("\",\"points\":[[");
    adc_code(x);
    text(",0]");
    for (unsigned i = 0; i < 2 && curve->span_q4[i]; ++i)
    {
        x += curve->span_q4[i];
        y += curve->rise[i];
        text(",[");
        adc_code(x);
        text(",");
        number(y);
        text("]");
    }
    text("]}");
}

static void show_calibration(void)
{
    wm_session_t s;
    runtime_session(&s);
    text("OK ADC in counts, calibration=");
    text(wm_session_calibration_dirty(&s) ? "unsaved" : "clean");
    text("\r\n");
    show_channel(WM_VOLTAGE, &s.working.channel[WM_VOLTAGE]);
    show_channel(WM_CURRENT, &s.working.channel[WM_CURRENT]);
    show_storage(&s.store);
}

static void show_channel(wm_channel_t channel, const wm_channel_cal_t *cal)
{
    text(channel == WM_VOLTAGE ? "volt " : "curr ");
    text(cal->a.value || cal->b.value ? "measured" : "nominal");
    text(" zero=");
    if (cal->has_zero)
    {
        adc_code(cal->zero_q4);
    }
    else
    {
        text("-");
    }
    for (unsigned i = 0; i < 2; ++i)
    {
        const wm_reference_t *ref = i ? &cal->b : &cal->a;
        text(i ? " B=" : " A=");
        if (ref->value)
        {
            adc_code(ref->adc_q4);
            text("/");
            number(ref->value);
            text(units[channel]);
        }
        else
        {
            text("-");
        }
    }
    text("\r\n");
}

static void show_storage(const wm_store_t *store)
{
    text("storage=");
    text(health[store->health]);
    text(" generation=");
    number(store->generation);
    text(" main=");
    text(pages[store->main]);
    text(" backup=");
    text(pages[store->backup]);
    text(" boot_main=");
    text(pages[store->boot_main]);
    text(" boot_backup=");
    text(pages[store->boot_backup]);
    text("\r\n");
}

static void finish_request(void)
{
    wm_completion_t event;
    if (!runtime_take_completion(&event))
    {
        return;
    }
    pending = false;
    if (used)
    {
        /* A reply can arrive while the operator types the next command. */
        text("\r\n");
    }
    wm_session_t s;
    runtime_session(&s);
    if (event.capture)
    {
        const wm_capture_t *cap = &s.capture;
        text(event.ok ? "OK " : "ERR capture failed ");
        text(cap->channel == WM_VOLTAGE ? "volt " : "curr ");
        text(points[cap->point]);
        if (event.ok)
        {
            const wm_channel_cal_t *cal = &s.working.channel[cap->channel];
            text(" ADC=");
            adc_code(cap->point == WM_POINT_ZERO ? cal->zero_q4 :
                     cap->point == WM_POINT_A ? cal->a.adc_q4 : cal->b.adc_q4);
            text(" value=");
            number(cap->value);
            text(units[cap->channel]);
        }
        if (cap->minimum != UINT16_MAX)
        {
            text(" min=");
            number(cap->minimum);
            text(" max=");
            number(cap->maximum);
        }
        text("\r\n");
    }
    else
    {
        text(event.ok ? "OK " : "ERR ");
        text("write=");
        text(health[event.storage]);
        text(event.restarted ? " ADC=running " : " ADC=restart-failed ");
        show_storage(&s.store);
        if (s.store.destroyed)
        {
            text("Reboot to load defaults\r\n");
        }
    }
    text("> ");
    for (unsigned i = 0; i < used; ++i)
    {
        write_char(console, line[i]);
    }
}

// -----------------------------------------------------------------------------
// Decimal parsing and output
// -----------------------------------------------------------------------------

static bool positive_decimal(const char *args, uint32_t *value)
{
    uint32_t n = 0;
    if (!args)
    {
        return false;
    }
    while (*args)
    {
        unsigned digit = (unsigned)(*args++ - '0');
        if (digit > 9U || n > (UINT32_MAX - digit) / 10U)
        {
            return false;
        }
        n = 10U * n + digit;
    }
    *value = n;
    return n != 0;
}

static void adc_code(uint32_t q4)
{
    number(q4 / 16U);
    unsigned remainder = q4 % 16U;
    if (remainder)
    {
        text(".");
        do
        {
            remainder *= 10U;
            number(remainder / 16U);
            remainder %= 16U;
        } while (remainder);
    }
}

static void number(uint32_t n)
{
    char digits[10];
    unsigned pos = sizeof digits;
    do
    {
        digits[--pos] = (char)('0' + n % 10U);
        n /= 10U;
    } while (n);
    while (pos < sizeof digits)
    {
        write_char(console, digits[pos++]);
    }
}

static void text(const char *s)
{
    while (*s)
    {
        write_char(console, *s++);
    }
}

static void write_char(EmbeddedCli *cli, char c)
{
    (void)cli;
    if (!feeding && !detached)
    {
        stream_put(c);
    }
}
