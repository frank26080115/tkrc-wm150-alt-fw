There are two ways of flashing this firmware to the WM150: through the factory bootloader, and through SWD

You must first make sure the firmware is even compatible. You can do this by opening up the unit and reading the version number printed on the PCB.

# Opening the WM150

Open up the WM150. The rubber feet under it hides 4 small screws, unscrew these to open it up. The LCD screen will be attached by a ribbon cable, the ribbon cable connector can be released to free up the LCD screen temporarily.

Make a note of the PCB version. Mine is v1.3 and the firmware here is compatible with PCB v1.x only.

# Through the Factory Bootloader

Use the `app.upg` file, while following the official instructions from ToolkitRC's user manual.

This may not be actually possible, as their bootloader might not actually work at all. If you can it to work, great. ToolkitRC's technical support dances around the issue dodging the question. So I never got this to work.

# Through SWD

**The first SWD installation requires a full chip erase.** This permanently removes the factory bootloader, firmware, calibration and settings. The new firmware will use built-in calibration values. Check the readings against your own equipment after flashing.

You need an ST-Link, Black Magic Probe or another 3.3 V SWD probe, programming software that supports the **GigaDevice GD32F103CBT6**, and the release file **`fw-wm150-bootld-and-app.hex`**. This file contains both the new bootloader and the application.

Open the WM150 (see instructions above)

You will see a row of 5 pins at the bottom right of the PCB. If you flip over the PCB, you will see these are labelled, from left to right:

1. DIO
2. 3V3
3. CLK
4. RST
5. GND

## Wiring

Disconnect the battery, load, servo and USB power before wiring. Match the labels on the WM150 to the signals on your probe. Pin numbers vary between probes.

| WM150 | SWD probe |
| --- | --- |
| DIO | SWDIO |
| 3V3 | VTref, Vtarget or target voltage **sense input** |
| CLK | SWCLK |
| RST | NRST or nRESET |
| GND | GND |

Power the WM150 through its own USB port. Leave probe target power disabled. If the probe's 3.3 V pin is a power **output**, leave it disconnected. Never connect 5 V to the header.

## Programming

1. Connect the probe to the PC. Select SWD and start with a slow clock, around 100 kHz if adjustable. Scan for the target. If it won't attach, check power and wiring, then use **connect under reset** with RST connected.
2. Confirm the chip marking and flash layout. The GD32F103CBT6 has **128 KiB of flash starting at `0x08000000`**, in 1 KiB pages. A probe may identify the CPU as a Cortex-M3 or an STM32F1-compatible device. Detecting the CPU does not mean the flash is readable.
3. If read protection is enabled, use the programmer's **unlock** or **remove read protection** operation for the GD32F103. Accept the full chip erase. If protection is already off, perform a full chip erase for this first installation. If the tool cannot unlock this chip, stop and use a supported programmer. See [GigaDevice's manual, section 2.3.11](https://www.gd32mcu.com/data/documents/userManual/GD32F10x_User_Manual_Rev2.9.pdf#page=53).
4. Power cycle the WM150, reconnect over SWD and halt the CPU. Confirm that flash is readable and erased. A blank check should report all bytes as `0xFF`.
5. Program `fw-wm150-bootld-and-app.hex` as **Intel HEX**. Use the addresses in the file with no extra offset. The bootloader starts at `0x08000000` and the application at `0x08009000`. Verify both regions against the file before resetting.
6. Disconnect the debugger, remove power and disconnect the probe. Reconnect the LCD if necessary. Power the WM150 by USB with the servo disconnected. Look for the splash screen and meter display. Open the USB serial port and send `version` and `calib_view` to check the installation.

For subsequent updates, use `fw_update.py` with `fw-wm150-app.bin` over USB. This preserves your saved calibration and settings.

## Getting commands for your probe

If you're using an AI assistant, give it this guide, the path to the HEX file, your operating system, the exact probe model and the firmware running on the probe. For example, an ST-Link running Black Magic firmware uses the Black Magic workflow.

> Identify the connected probe and available programming tools. Use the SWD procedure above to install the combined HEX on the WM150. A full chip erase of this target is authorized. If more than one target is connected, ask me which one to use. Check that the tool supports GD32F103 flash operations, verify both programmed regions and report the result. Leave read protection disabled.
