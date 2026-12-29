/*
 * The photo firmware needs only a small set of commands. This file collects a line from the
 * USB terminal, checks the number after show_demo and asks demo_screens.c to display that
 * picture. It also provides help and reset commands so the operator can return to the
 * bootloader after taking photos.
 */
#include "demo_cli.h"

#include "middle/usb_cdc.h"
#include "sys_utils.h"

#include <string.h>

static const char help[] = "show_demo 0-4 splash, 5 small, 6 large, 7 old, 8 PC stream, 9 boot image\r\n"
                           "bootloader   Restart in USB HID loader\r\n"
                           "reboot       Restart the demo\r\n> ";

static uint8_t packet[USB_CDC_PACKET_SIZE];
static size_t  pos, length;
static char    line[32];
static size_t  used;
static bool    invalid, after_cr;

/* Allow a three-byte backspace echo per input byte and one complete reply. */
static uint8_t output[3 * USB_CDC_PACKET_SIZE + sizeof help];
static size_t  sent, queued;

static const char* dispatch(void);
static void        append(const char* text);

void demo_cli_init(void)
{
    usb_cdc_init();
}

void demo_cli_poll(void)
{
    if (usb_cdc_new_session())
    {
        pos = length = used = sent = queued = 0;
        invalid = after_cr = false;
        if (usb_cdc_online())
        {
            append("> ");
        }
    }
    /* A USB write can accept part of a reply or none at all. Keep the remaining
     * bytes for the next pass before echoing any more input. */
    if (sent != queued)
    {
        sent += usb_cdc_write(output + sent, queued - sent);
        return;
    }
    sent = queued = 0;
    if (pos == length)
    {
        pos    = 0;
        length = usb_cdc_read(packet);
    }
    while (pos < length && !usb_cdc_session_changed())
    {
        uint8_t c    = packet[pos++];
        bool    skip = after_cr && c == '\n';
        after_cr     = c == '\r';
        if (skip)
        {
            continue;
        }
        if (c == '\r' || c == '\n')
        {
            append("\r\n");
            line[used] = 0;
            append(invalid ? "ERR invalid line\r\n> " : dispatch());
            used    = 0;
            invalid = false;
            break;
        }
        if (c == '\b' || c == 127)
        {
            if (used)
            {
                --used;
                append("\b \b");
            }
        }
        else if (c >= ' ' && c <= '~' && used < sizeof line - 1)
        {
            line[used++]     = c;
            output[queued++] = c;
        }
        else
        {
            invalid = true;
        }
    }
}

static const char* dispatch(void)
{
    if (!used)
    {
        return "> ";
    }
    if (!strcmp(line, "help") || !strcmp(line, "help show_demo"))
    {
        return help;
    }
    if (!strcmp(line, "help bootloader"))
    {
        /* fw_update.py checks this signature before requesting HID entry. */
        return " * bootloader\r\nRestart in USB HID loader\r\n> ";
    }
    if (!strcmp(line, "bootloader") || !strcmp(line, "reboot"))
    {
        system_reset(line[0] == 'b');
        return "";
    }
    static const char prefix[] = "show_demo ";
    /* sizeof includes the terminating zero in the prefix. The command must have
     * exactly one digit in that position, so its length matches sizeof prefix. */
    if (used == sizeof prefix && !memcmp(line, prefix, sizeof prefix - 1))
    {
        char digit = line[used - 1];
        if (digit >= '0' && digit <= '9')
        {
            return demo_show(digit - '0') ? "OK\r\n> " : "ERR display\r\n> ";
        }
    }
    return "ERR use show_demo 0-9 or help\r\n> ";
}

static void append(const char* text)
{
    size_t n = strlen(text);
    memcpy(output + queued, text, n);
    queued += n;
}
