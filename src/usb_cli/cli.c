/*
 * This is where text typed into a USB terminal becomes a meter command. A line may arrive in
 * several USB packets, so the console collects characters until it has a complete command for
 * Embedded CLI to dispatch. Some commands, such as taking a one-second average, finish later.
 * The console remembers the pending reply and discards it if the terminal disconnects before
 * the result is ready.
 */

// -----------------------------------------------------------------------------
// Includes and configuration
// -----------------------------------------------------------------------------

#include "usb_cli/cli.h"

#include "middle/usb_cdc.h"
#include "runtime.h"
#include "usb_cli/stream.h"
#include "sys_utils.h"
#include "version.h"

#define EMBEDDED_CLI_IMPL
#include "embedded_cli.h"

#define LINE_MAX_BYTES 62U

typedef enum
{
    VERSION,
    REBOOT,
    BOOTLOADER,
    SET_PWM,
    LAYOUT,
    SAVE_LAYOUT,
    CAPTURE,
    CLEAR,
    VIEW,
    CANCEL,
    SAVE,
    DESTROY,
    START_LOG,
    END_LOG,
    START_ADC,
    END_ADC,
    START_FAST,
    SLOW_SAMPLE,
    SET_REFERENCE
} operation_t;

typedef struct
{
    const char*  name;
    const char*  help;
    operation_t  op;
    wm_channel_t channel;
    wm_point_t   point;
} command_t;

static const command_t commands[] = {
    {"version", "Show firmware version", VERSION, 0, 0},
    {"reboot", "Restart the meter", REBOOT, 0, 0},
    /* fw_update.py checks for "USB HID loader" in the help reply before
     * sending a reset command to a device on a shared USB product ID. */
    {"bootloader", "Request USB HID loader and restart", BOOTLOADER, 0, 0},
    {"pwm", "<us> 900-2100, negative for knob", SET_PWM, 0, 0},
    {"start_log", "[25|50|100] Measurement CSV, ms", START_LOG, 0, 0},
    {"end_log", "Stop measurement CSV", END_LOG, 0, 0},
    {"start_adc", "ADC CSV, 100 ms", START_ADC, 0, 0},
    {"end_adc", "Stop ADC CSV", END_ADC, 0, 0},
    {"start_fast", "[10000|20000|25000|40000|50000|100000] Hz until reset", START_FAST, 0, 0},
    {"layout", "[random|knob|small|large] Show or stage policy", LAYOUT, 0, 0},
    {"layout_save", "Save layout only", SAVE_LAYOUT, 0, 0},
    {"slow_sample", "One-second voltage and current averages", SLOW_SAMPLE, 0, 0},
    {"calib_volt_zero", "Capture zero voltage", CAPTURE, WM_VOLTAGE, WM_POINT_ZERO},
    {"calib_volt_zero_shift", "Capture zero and shift voltage A/B", CAPTURE, WM_VOLTAGE, WM_POINT_ZERO_SHIFT},
    {"calib_volt_a", "<mV> Capture voltage A", CAPTURE, WM_VOLTAGE, WM_POINT_A},
    {"calib_volt_b", "<mV> Capture voltage B", CAPTURE, WM_VOLTAGE, WM_POINT_B},
    {"calib_curr_zero", "Capture zero current", CAPTURE, WM_CURRENT, WM_POINT_ZERO},
    {"calib_curr_zero_shift", "Capture zero and shift current A/B", CAPTURE, WM_CURRENT, WM_POINT_ZERO_SHIFT},
    {"calib_curr_a", "<mA> Capture current A", CAPTURE, WM_CURRENT, WM_POINT_A},
    {"calib_curr_b", "<mA> Capture current B", CAPTURE, WM_CURRENT, WM_POINT_B},
    {"calib_volt_a_set", "<mV> <ADC>", SET_REFERENCE, WM_VOLTAGE, WM_POINT_A},
    {"calib_volt_b_set", "<mV> <ADC>", SET_REFERENCE, WM_VOLTAGE, WM_POINT_B},
    {"calib_curr_a_set", "<mA> <ADC>", SET_REFERENCE, WM_CURRENT, WM_POINT_A},
    {"calib_curr_b_set", "<mA> <ADC>", SET_REFERENCE, WM_CURRENT, WM_POINT_B},
    {"calib_clear", "<volt|curr> <zero|a|b> Remove a point", CLEAR, 0, 0},
    {"calib_view", "Show calibration and storage health", VIEW, 0, 0},
    {"calib_cancel", "Undo calibration edits", CANCEL, 0, 0},
    {"calib_save", "Save calibration only", SAVE, 0, 0},
    {"calib_destroy", "Erase both settings pages including layout", DESTROY, 0, 0}};

#define COMMAND_COUNT (sizeof commands / sizeof commands[0])

static const char* const policies[] = {"random", "knob", "small", "large"};
static const char* const points[]   = {"zero", "a", "b", "zero_shift"};
static const char* const units[]    = {[WM_VOLTAGE] = "mV", [WM_CURRENT] = "mA"};
static const char* const pages[]    = {"erased", "invalid", "valid", "newer"};
static const char* const health[]   = {
    "ok", "corrupt", "conflict", "newer", "degraded", "io-error", "invalid", "destroyed", "busy"};

// -----------------------------------------------------------------------------
// State and function prototypes
// -----------------------------------------------------------------------------

static EmbeddedCli* console;
/* Fixed CLI state and buffers, plus one binding and flag per command including help.
 * Binding pointers are wider in the host tests than on the MCU. */
static CLI_UINT storage[BYTES_TO_CLI_UINTS(384U + (COMMAND_COUNT + 1U) * (sizeof(CliCommandBinding) + 1U))];
static uint8_t  input[USB_CDC_PACKET_SIZE];
static size_t   input_pos, input_len;
static char     line[LINE_MAX_BYTES + 1];
static unsigned used;
static bool     invalid, after_cr, feeding, pending, detached;

static void service_session(void);
static void start_console(void);
static void reset_buffers(void);
static void receive_byte(uint8_t c);
static void dispatch_line(void);
static void csv_command(char* s);
static bool select_stream(operation_t op, const char* args);
static bool valid_help(const char* text);
static void command(EmbeddedCli* cli, char* args, void* context);
static void unknown(EmbeddedCli* cli, CliCommand* cmd);
static void set_layout(const char* args);
static bool two_arguments(char* args, const char** first, const char** second);
static void set_reference(const command_t* cmd, char* args);
static bool clear_point(char* args);
static void show_calibration(void);
static void fast_header(uint32_t rate_hz);
static void fast_curve(const wm_session_t* s, wm_channel_t channel);
static void calibration_json(const wm_settings_t* settings, wm_channel_t channel);
static void json_point(uint32_t q4, uint32_t value, bool present);
static void show_channel(wm_channel_t channel, const wm_channel_cal_t* cal, bool fast);
static void show_storage(const wm_store_t* store);
static void finish_request(void);
static void show_sample(const wm_session_t* s, wm_channel_t channel);
static void show_value(wm_channel_t channel, uint16_t adc_q4, uint32_t value);
static void show_range(const wm_capture_stats_t* stats);
static bool positive_decimal(const char* args, uint32_t* value);
static bool parse_adc(const char* s, uint16_t* q4);
static void adc_code(uint32_t q4);
static void number(uint32_t n);
static void text(const char* s);
static void write_char(EmbeddedCli* cli, char c);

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
    /* start_fast permanently hands USB to the sample stream until reset. An
     * ordinary terminal disconnect leaves detached false so we can reconnect. */
    if (detached)
    {
        return;
    }

    /* Poll USB even when console is NULL. The first connection and every
     * reconnect create the console here. An earlier NULL check would
     * prevent us from ever seeing that first connection. */
    service_session();

    /* Check the resulting state on every poll. We may still be waiting
     * for a terminal, have just disconnected, or have failed CLI setup. */
    if (!console)
    {
        return;
    }

    /* A command can be accepted long before the result is ready. Only ask for it
     * when we can queue the whole reply, since reading a completed result also
     * releases its slot in the runtime. */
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
    /* A CSV command can also switch to the full fast header. */
    while (input_pos < input_len && stream_space() >= WM_REPLY_SPACE && !cli_session_changed())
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
    /* No change means keep the existing console, which may still be NULL. */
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
    console   = NULL;
    input_pos = input_len = 0;
    used                  = 0;
    invalid = after_cr = feeding = pending = false;
}

static void start_console(void)
{
    EmbeddedCliConfig config = {.invitation         = "", /* Defer the prompt until asynchronous work finishes. */
                                .rxBufferSize       = 8,
                                .cmdBufferSize      = LINE_MAX_BYTES + 2,
                                .historyBufferSize  = 96,
                                .maxBindingCount    = COMMAND_COUNT,
                                .cliBuffer          = storage,
                                .cliBufferSize      = sizeof storage,
                                .enableAutoComplete = false};
    console                  = embeddedCliNew(&config);
    if (!console)
    {
        return;
    }
    for (unsigned i = 0; i < COMMAND_COUNT; ++i)
    {
        CliCommandBinding binding = {.name    = commands[i].name,
                                     .help    = commands[i].help,
                                     .context = (void*)&commands[i],
                                     .binding = command};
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
    /* Some terminals send both CR and LF for one press of Enter. The LF
     * can arrive in a separate USB packet and must not run a second line. */
    bool skip = after_cr && c == '\n';
    after_cr  = c == '\r';
    if (skip)
    {
        return;
    }
    if (c == '\r' || c == '\n')
    {
        dispatch_line();
        used    = 0;
        invalid = false;
        /* A long command prints its prompt when it finishes. A stream must stay
         * free of prompt characters because the PC reads it as data. */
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
static void csv_command(char* s)
{
    s += strspn(s, " ");
    char* args = strchr(s, ' ');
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

static bool select_stream(operation_t op, const char* args)
{
    if (args && op != START_LOG && op != START_FAST)
    {
        return false;
    }
    wm_stream_t mode;
    unsigned    period = 100;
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
    {
        uint32_t hz = 0;
        if (args && (*args == '0' || !positive_decimal(args, &hz)))
        {
            return false;
        }
        if (!runtime_start_stream(WM_FAST, hz))
        {
            return false;
        }
        text("OK\r\n");
        /* Queue the header using the actual selected rate. Detaching stops the
         * command parser but leaves these bytes queued ahead of the samples. */
        fast_header(runtime_fast_hz());
        cli_detach();
        return true;
    }
    default:
        return false;
    }

    if (!stream_start_csv(mode, period))
    {
        return false;
    }
    text("OK\r\n");
    return true;
}

static bool valid_help(const char* s)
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

static void command(EmbeddedCli* cli, char* args, void* context)
{
    (void)cli;
    const command_t* cmd = context;
    if (cli_session_changed())
    {
        return;
    }
    if (args && cmd->op != LAYOUT && cmd->op != CAPTURE && cmd->op != CLEAR && cmd->op != START_LOG &&
        cmd->op != START_FAST && cmd->op != SET_PWM && cmd->op != SET_REFERENCE)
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
            text(cmd->op == START_LOG    ? "ERR expected 25|50|100 ms\r\n"
                 : cmd->op == START_FAST ? "ERR invalid rate or stream unavailable\r\n"
                                         : "ERR stream unavailable\r\n");
        }
        return;
    case VERSION:
        text("ToolkitRC WM150 Power Meter\r\n");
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
        text(runtime_set_pwm(negative ? -1 : (int32_t)value) ? "OK\r\n"
                                                             : "ERR PWM unavailable or outside 900-2100 us\r\n");
        return;
    }
    case LAYOUT:
        set_layout(args);
        return;
    case VIEW:
        show_calibration();
        return;
    case SET_REFERENCE:
        set_reference(cmd, args);
        return;
    case CLEAR:
        text(clear_point(args) ? "OK\r\n" : "ERR cannot clear point, use volt|curr zero|a|b\r\n");
        return;
    case CANCEL:
        text(runtime_cancel() ? "OK\r\n" : "ERR cannot restore calibration\r\n");
        return;
    /* The remaining commands start work that can take many passes through the main
     * loop. Here pending means the runtime accepted the request. Only
     * finish_request() can report its outcome. */
    case SLOW_SAMPLE:
        pending = runtime_slow_sample();
        break;
    case CAPTURE:
    {
        bool zero = cmd->point == WM_POINT_ZERO || cmd->point == WM_POINT_ZERO_SHIFT;
        if (zero ? args != NULL : !positive_decimal(args, &value))
        {
            text(zero ? "ERR no arguments expected\r\n" : "ERR expected positive decimal integer\r\n");
            return;
        }
        pending = runtime_capture(cmd->channel, cmd->point, value);
        break;
    }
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

static void unknown(EmbeddedCli* cli, CliCommand* cmd)
{
    (void)cli;
    (void)cmd;
    text("ERR unknown command, try help\r\n");
}

static void set_layout(const char* args)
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
    wm_session_t          s;
    runtime_snapshot(&frame);
    runtime_session(&s);
    text(frame.large ? "OK active=large pending=" : "OK active=small pending=");
    text(policies[s.working.font_policy]);
    text(" saved=");
    text(s.store.has_record ? policies[s.store.committed.font_policy] : "none");
    text("\r\n");
}

static bool two_arguments(char* args, const char** first, const char** second)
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
    *first  = embeddedCliGetToken(args, 1);
    *second = embeddedCliGetToken(args, 2);
    return true;
}

static void set_reference(const command_t* cmd, char* args)
{
    const char *   value, *adc;
    wm_reference_t ref;
    if (!two_arguments(args, &value, &adc) || !positive_decimal(value, &ref.value) || !parse_adc(adc, &ref.adc_q4))
    {
        text("ERR expected positive integer ");
        text(units[cmd->channel]);
        text(" and ADC counts below 4095 (up to 4 decimal places)\r\n");
        return;
    }
    if (!runtime_set_reference(cmd->channel, cmd->point, ref))
    {
        text("ERR cannot set reference, check zero < A < B and storage\r\n");
        return;
    }
    text(cmd->channel == WM_VOLTAGE ? "OK volt " : "OK curr ");
    text(points[cmd->point]);
    show_value(cmd->channel, ref.adc_q4, ref.value);
    text("\r\n");
}

static bool clear_point(char* args)
{
    const char *name, *point;
    if (!two_arguments(args, &name, &point) || (strcmp(name, "volt") && strcmp(name, "curr")))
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
static void fast_header(uint32_t rate_hz)
{
    wm_session_t s;
    runtime_session(&s);
    text("{\"format\":\"wm150-v1\",\"firmware\":\"");
    text(firmware_version);
    text("\",\"rate_hz\":");
    number(rate_hz);
    text(",\"current_delay_ns\":");
    number(WM_FAST_CURRENT_DELAY_NS(rate_hz));
    text(",\"adc_bits\":12,\"bytes_per_pair\":4,\"tags\":[\"V_lo6\",\"V_hi6\",\"I_lo6\",\"I_hi6\"]");
    text(",\"voltage_mV\":");
    fast_curve(&s, WM_VOLTAGE);
    text(",\"current_mA\":");
    fast_curve(&s, WM_CURRENT);
    text(",\"calibration\":{\"rates_hz\":[");
    number(WM_CAL_LOW_HZ);
    text(",");
    number(WM_CAL_HIGH_HZ);
    text("],\"slow_scan_us\":");
    number(WM_FULL_SCAN_US);
    text(",\"unsaved\":");
    text(wm_session_calibration_dirty(&s) ? "true" : "false");
    /* dual is how this firmware is about to sample. fast_dual is how
     * the stored points were measured. After a firmware change these
     * can disagree, so the PC checks both before using the fast curves. */
    text(",\"dual\":");
    text(WM_FAST_DUAL_ADC ? "true" : "false");
    text(",\"fast_dual\":");
    text(s.working.fast_dual ? "true" : "false");
    text(",\"voltage_mV\":");
    calibration_json(&s.working, WM_VOLTAGE);
    text(",\"current_mA\":");
    calibration_json(&s.working, WM_CURRENT);
    text("}}\n");
}

/* Despite the name, fast_curve() writes the normal meter curve into the
 * fast header as a fallback. The PC uses it when the selected rate lacks
 * matching fast calibration. Start at zero and add each segment's width
 * and rise to recover absolute points. A nominal voltage point can lie
 * beyond the ADC range because it only describes a slope. */
static void fast_curve(const wm_session_t* s, wm_channel_t channel)
{
    const wm_channel_cal_t* cal   = &s->working.channel[channel];
    const wm_curve_t*       curve = &s->curves.channel[channel];
    uint32_t                x = curve->zero_q4, y = 0;
    text("{\"source\":\"");
    text(cal->a.value || cal->b.value ? "measured" : "nominal");
    text("\",\"points\":[");
    json_point(x, 0, true);
    for (unsigned i = 0; i < 2 && curve->span_q4[i]; ++i)
    {
        x += curve->span_q4[i];
        y += curve->rise[i];
        text(",");
        json_point(x, y, true);
    }
    text("]}");
}

/* Fixed slots preserve the difference between a missing point and a
 * measured zero. Keep the original meter curve above as the fallback. */
static void calibration_json(const wm_settings_t* settings, wm_channel_t channel)
{
    static const char* const keys[] = {"{\"slow\":[", ",\"low\":[", ",\"high\":["};
    for (unsigned mode = 0; mode < WM_CAL_COUNT; ++mode)
    {
        wm_channel_cal_t c = wm_calibration_points(settings, channel, mode);
        text(keys[mode]);
        json_point(c.zero_q4, 0, c.has_zero);
        text(",");
        json_point(c.a.adc_q4, c.a.value, c.a.value != 0);
        text(",");
        json_point(c.b.adc_q4, c.b.value, c.b.value != 0);
        text("]");
    }
    text("}");
}

static void json_point(uint32_t q4, uint32_t value, bool present)
{
    if (!present)
    {
        text("null");
        return;
    }
    text("[");
    adc_code(q4);
    text(",");
    number(value);
    text("]");
}

static void show_calibration(void)
{
    wm_session_t s;
    runtime_session(&s);
    text("OK ADC in counts, calibration=");
    text(wm_session_calibration_dirty(&s) ? "unsaved" : "clean");
    text("\r\n");
    for (unsigned mode = 0; mode < WM_CAL_COUNT; ++mode)
    {
        if (mode != WM_CAL_METER)
        {
            if (!wm_has_fast_calibration(&s.working))
            {
                break;
            }
            text(mode == WM_CAL_LOW ? "10 kHz " : "100 kHz ");
            text(s.working.fast_dual ? "dual\r\n" : "sequential\r\n");
        }
        wm_channel_cal_t v = wm_calibration_points(&s.working, WM_VOLTAGE, mode);
        wm_channel_cal_t i = wm_calibration_points(&s.working, WM_CURRENT, mode);
        show_channel(WM_VOLTAGE, &v, mode != WM_CAL_METER);
        show_channel(WM_CURRENT, &i, mode != WM_CAL_METER);
    }
    show_storage(&s.store);
}

static void show_channel(wm_channel_t channel, const wm_channel_cal_t* cal, bool fast)
{
    text(channel == WM_VOLTAGE ? "volt " : "curr ");
    bool measured = cal->a.value || cal->b.value;
    if (fast)
    {
        text(cal->has_zero && measured ? "measured" : "incomplete");
    }
    else
    {
        text(measured ? "measured" : "nominal");
    }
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
        const wm_reference_t* ref = i ? &cal->b : &cal->a;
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

static void show_storage(const wm_store_t* store)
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
    text(" current_source=");
    text(store->has_record ? "saved" : store->factory_current ? "factory" : "defaults");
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
    if (event.capture && s.capture.paired)
    {
        if (event.ok)
        {
            text("OK scans=");
            number(s.capture.count);
            text("\r\n");
            show_sample(&s, WM_VOLTAGE);
            show_sample(&s, WM_CURRENT);
        }
        else
        {
            text("ERR slow_sample interrupted\r\n");
        }
    }
    else if (event.capture)
    {
        const wm_capture_t* cap = &s.capture;
        text(event.ok ? "OK " : "ERR capture failed ");
        text(cap->channel == WM_VOLTAGE ? "volt " : "curr ");
        text(points[cap->point]);
        if (event.ok)
        {
            show_value(cap->channel, wm_capture_mean_q4(cap, cap->channel), cap->value);
        }
        show_range(&cap->raw[cap->channel]);
        if (event.ok && cap->has_fast)
        {
            text(" 10kHz=");
            adc_code(cap->fast_q4[0]);
            text(" 100kHz=");
            adc_code(cap->fast_q4[1]);
        }
        text("\r\n");
        if (event.ok && cap->point == WM_POINT_ZERO_SHIFT)
        {
            show_channel(cap->channel, &s.working.channel[cap->channel], false);
        }
    }
    else
    {
        text(event.ok ? "OK " : "ERR ");
        text("write=");
        text(health[event.storage]);
        /* The settings can be safely written even if the ADC fails to restart.
         * Report both results so the operator knows which step failed. */
        text(event.restarted ? " ADC=running " : " ADC=restart-failed ");
        show_storage(&s.store);
        if (s.store.destroyed)
        {
            text("Reboot to load ");
            text(s.store.factory_current ? "factory current calibration\r\n" : "defaults\r\n");
        }
    }
    text("> ");
    for (unsigned i = 0; i < used; ++i)
    {
        write_char(console, line[i]);
    }
}

static void show_sample(const wm_session_t* s, wm_channel_t channel)
{
    const wm_capture_t*       cap   = &s->capture;
    const wm_capture_stats_t* stats = &cap->raw[channel];
    text(channel == WM_VOLTAGE ? "volt" : "curr");
    show_value(channel,
               wm_capture_mean_q4(cap, channel),
               wm_convert_mean(&s->curves.channel[channel], stats->sum, cap->count));
    show_range(stats);
    text(stats->maximum == WM_ADC_FULL_SCALE ? " clipped\r\n" : "\r\n");
}

static void show_value(wm_channel_t channel, uint16_t adc_q4, uint32_t value)
{
    text(" ADC=");
    adc_code(adc_q4);
    text(" value=");
    number(value);
    text(units[channel]);
}

static void show_range(const wm_capture_stats_t* stats)
{
    if (stats->minimum != UINT16_MAX)
    {
        text(" min=");
        number(stats->minimum);
        text(" max=");
        number(stats->maximum);
    }
}

// -----------------------------------------------------------------------------
// Decimal parsing and output
// -----------------------------------------------------------------------------

static bool positive_decimal(const char* args, uint32_t* value)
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

/* Parse ordinary ADC counts, rounding once to the stored 1/16-count grid. */
static bool parse_adc(const char* s, uint16_t* q4)
{
    if (*s < '0' || *s > '9')
    {
        return false;
    }
    uint32_t whole = 0, fraction = 0, scale = 1;
    while (*s >= '0' && *s <= '9')
    {
        whole = whole * 10U + (*s++ - '0');
        if (whole >= WM_ADC_FULL_SCALE)
        {
            return false;
        }
    }
    if (*s == '.')
    {
        ++s;
        while (*s >= '0' && *s <= '9' && scale < 10000U)
        {
            fraction = fraction * 10U + (*s++ - '0');
            scale *= 10U;
        }
        if (scale == 1)
        {
            return false;
        }
    }
    /* For "116.6875", whole is 116 and the fraction is 6875/10000.
     * That is 116 * 16 + 11 = 1867 in storage. Round the fraction
     * before checking the limits because 4094.9999 rounds up to 4095. */
    *q4 = whole * 16U + (fraction * 16U + scale / 2U) / scale;
    return !*s && *q4 && *q4 < WM_ADC_Q4_MAX;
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
    char     digits[10];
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

static void text(const char* s)
{
    while (*s)
    {
        write_char(console, *s++);
    }
}

static void write_char(EmbeddedCli* cli, char c)
{
    (void)cli;
    if (!feeding && !detached)
    {
        stream_put(c);
    }
}
