/* WM150 USB serial console. All command callbacks run in the foreground. */

// -----------------------------------------------------------------------------
// Includes
// -----------------------------------------------------------------------------

#include "cli.h"

#include "middle/usb_cdc.h"
#include "sys_utils.h"
#include "version.h"

#define EMBEDDED_CLI_IMPL
#include "embedded_cli.h"

// -----------------------------------------------------------------------------
// Globals
// -----------------------------------------------------------------------------

static EmbeddedCli *console;
static CLI_UINT storage[BYTES_TO_CLI_UINTS(512)];
static uint8_t input[USB_CDC_PACKET_SIZE];
static size_t input_pos, input_len;
static uint8_t output[256];
static size_t output_pos, output_len;

// -----------------------------------------------------------------------------
// Function Prototypes
// -----------------------------------------------------------------------------

static void start_session(void);
static void command_version(EmbeddedCli *cli, char *args, void *context);
static void command_reboot(EmbeddedCli *cli, char *args, void *context);
static void write_char(EmbeddedCli *cli, char c);

// -----------------------------------------------------------------------------
// Main flow
// -----------------------------------------------------------------------------

void cli_init(void)
{
    usb_cdc_init();
}

void cli_process(void)
{
    if (usb_cdc_new_session())
    {
        start_session();
    }
    if (!console)
    {
        return;
    }

    /* Drain each reply before consuming more input. If the PC stops reading,
     * the OUT endpoint will NAK further packets while the meter keeps running. */
    if (output_pos == output_len)
    {
        output_pos = output_len = 0;
        if (input_pos == input_len)
        {
            input_pos = 0;
            input_len = usb_cdc_read(input);
        }
        /* Reserve room for the longest reply (help) after echoing input. */
        while (input_pos < input_len && output_len < USB_CDC_PACKET_SIZE)
        {
            char c = (char)input[input_pos++];
            embeddedCliReceiveChar(console, c);
            embeddedCliProcess(console);
            if (c == '\r' || c == '\n')
            {
                break;
            }
        }
    }
    if (output_pos < output_len)
    {
        output_pos += usb_cdc_write(output + output_pos, output_len - output_pos);
    }
}

static void start_session(void)
{
    static const CliCommandBinding commands[] = {
        {.name = "version", .help = "Show firmware version", .binding = command_version},
        {.name = "reboot", .help = "Restart the meter", .binding = command_reboot}
    };
    input_pos = input_len = output_pos = output_len = 0;
    EmbeddedCliConfig config = {
        .invitation = "> ",
        .rxBufferSize = 8,
        .cmdBufferSize = 48,
        .historyBufferSize = 96,
        .maxBindingCount = sizeof(commands) / sizeof(commands[0]),
        .cliBuffer = storage,
        .cliBufferSize = sizeof(storage),
        .enableAutoComplete = false
    };
    console = embeddedCliNew(&config);
    if (!console)
    {
        return;
    }
    for (unsigned i = 0; i < config.maxBindingCount; ++i)
    {
        if (!embeddedCliAddBinding(console, commands[i]))
        {
            console = NULL;
            return;
        }
    }
    console->writeChar = write_char;
    embeddedCliProcess(console);
}

// -----------------------------------------------------------------------------
// Commands and output
// -----------------------------------------------------------------------------

static void command_version(EmbeddedCli *cli, char *args, void *context)
{
    (void)context;
    embeddedCliPrint(cli, args ? "Usage: version" : firmware_version);
}

static void command_reboot(EmbeddedCli *cli, char *args, void *context)
{
    (void)context;
    if (args)
    {
        embeddedCliPrint(cli, "Usage: reboot");
        return;
    }
    system_reset();
}

static void write_char(EmbeddedCli *cli, char c)
{
    (void)cli;
    if (output_len < sizeof(output))
    {
        output[output_len++] = (uint8_t)c;
    }
}
