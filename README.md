# tkrc-wm150-alt-fw

Application firmware for the ToolkitRC WM150 with a GD32F103CBT6.
This is an intermediate, hardware-untested build. Do not flash it.
See the [implementation plan](docs/new-firmware-impl/README.md).

The meter starts on the first complete five-channel ADC scan. PA8 immediately
follows the knob, including full travel, with no arming step. A normal-mode
ADC failure or detected PWM fault drives PA8 low until reboot.

## USB serial console

Connect a USB data cable and open the application's CDC ACM port in a
serial terminal. Use 115200 baud, 8 data bits, no parity, one stop bit
and local echo off. Press Enter to see the prompt. CR, LF and CRLF work.

| Command | Result |
| --- | --- |
| `version` | Prints the same [version string](src/version.c) as the LCD splash screen. |
| `reboot` | Calls `NVIC_SystemReset()`. Reopen the port after the normal boot sequence. |
| `help` | Lists the commands registered with Embedded CLI. |

The application uses the GigaDevice CDC example ID `28E9:018A` and product
string `GD32-CDC_ACM` for development. The device descriptor uses class
`02` and subclass `02` for [Windows Usbser.sys](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/usb-driver-installation-based-on-compatible-ids).
The [HID bootloader](bootloader/README.md) has its own USB identity. The
console accepts commands after the two-second splash. The numeric display
is temporary. Calibration, layout and streaming commands are still pending.

## Build and test

Run `build.bat` on Windows or `make` with the ARM GNU toolchain on PATH.
The build uses Python 3 to stamp the exact application length and CRC32.
Set `PYTHON=python3` on the Make command line if needed.
The Windows wrapper can also locate the tools bundled with STM32CubeIDE.
The application selects a random boot image and displays it with the version
for two seconds. [splash.json](art/splash/splash.json) selects the resolution
and palette size for each image. See the [generation commands and size comparison](src/data/readme.md)
for the 320 × 240 and 160 × 120 modes with four or eight colors.

Run `build.bat test` or `make test` to exercise startup, ADC, servo output,
measurement, calibration, settings recovery, fast stream production,
splash decoding, USB enumeration and CLI commands on the host.
The tests use a native C compiler, defaulting to Clang. Set `HOST_CC` to
select another compiler.

## Application layout

`build/wm150.bin` is a raw application image linked at **0x08009000**.
The application occupies up to 90 KiB on pages 36–125, ending just before
settings at `0x0801F800`. **Images over 57 KiB require the updated
[HID v4 bootloader](bootloader/README.md)**. Install that loader separately
if the device has the earlier 57 KiB build. HID updates can replace only
the application.
The build also produces `build/wm150.elf` and `build/wm150.map`.

Every default build reports the used and remaining application flash.
Run `build.bat size` or `make size` to repeat the check. The calculation
counts the entire stamped BIN, including the vectors, header and initial
RAM contents, against the HID updater's 92,160-byte application limit.

## HID update change log

**2026-12-25 · HID v4** — The application ELF and BIN now include a 16-byte
`WMF1` header after the interrupt vectors. Rebuild the application before
using the [v4 bootloader and updater](bootloader/README.md#updating-the-application).
Both ends check the image length and CRC32. A fresh upload restarts at page
zero even if a previous transfer stopped mid-page.

## Persistent data

The firmware can write two pages outside the application when it runs.

| Address | Use |
| --- | --- |
| `0x0801F800` | Main calibration and layout record |
| `0x0801FC00` | Backup copy |

Blank pages use nominal calibration and the small layout in RAM until an
explicit save. Boot can repair a damaged mirror from a valid one. The old
factory page at `0x08003400` is unused.
