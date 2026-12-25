# tkrc-wm150-alt-fw

Application firmware for the ToolkitRC WM150 with a GD32F103CBT6. The meter
follows the stock V1.16 application and adds a USB serial console.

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
console runs during calibration and normal operation. Automatic measurement
streaming is still planned.

## Build and test

Run `build.bat` on Windows or `make` with the ARM GNU toolchain on PATH.
The build uses Python 3 to stamp the exact application length and CRC32.
Set `PYTHON=python3` on the Make command line if needed.
The Windows wrapper can also locate the tools bundled with STM32CubeIDE.
The fonts and images are [stored in the source tree](src/data/readme.md).

Run `build.bat test` or `make test` to exercise measurements, calibration,
USB enumeration and CLI commands with simulated inputs and USB registers.
The tests use a native C compiler, defaulting to Clang. Set `HOST_CC` to
select another compiler.

## Application layout

`build/wm150.bin` is a raw application image linked at **0x08009000**.
It requires a bootloader that transfers control there. The linker reserves
the 57 KiB occupied by the stock update's erase pages for the application.
The build also produces `build/wm150.elf` and `build/wm150.map`.

Every default build reports the used and remaining application flash.
Run `build.bat size` or `make size` to repeat the check. The calculation
counts the entire stamped BIN, including the vectors, header and initial
RAM contents, against the HID updater's 58,368-byte application limit.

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
| `0x08003400` | A blank page starts calibration. The firmware saves progress after the zero, 5 A, 10 A and knob stages. After the last stage it waits for a restart. |
| `0x0801F800` | A blank page receives operating defaults on the first normal startup. |

Keep both pages free of bootloader code. The port rejects mismatched completed
calibration records and refuses to erase pages containing data beyond the
expected record. The application has been tested with simulated inputs only.
