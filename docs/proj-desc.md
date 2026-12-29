# tkrc-wm150-alt-fw

Application firmware for the ToolkitRC WM150 with a GD32F103CBT6.
The [v2.0 release record](docs/new-firmware-impl/04-streaming-and-release.md#release-record)
lists the two images, hashes and [offline checks](docs/new-firmware-impl/acceptance.md).
See the [first-board measurements](docs/bench-measurements.md) for hardware results and remaining calibration questions.

The meter starts on the first complete five-channel ADC scan. PA8 stays
an input with a weak pull-down until it reads low for one servo frame
(about 20 ms). While waiting, the meter shows `PWM OFF` in red. Pulses
start automatically at the current filtered knob position, including full
travel. A normal-mode ADC failure or failed PWM start keeps PWM off until
reboot. **Keep the driven load disconnected for installation
and first waveform checks.** The meter is silent, including at low voltage.

The bottom left alternates every two seconds between charge in mAh and
energy in Wh, starting with mAh. Both totals accumulate from the first
complete scan, including during the splash, and reset on reboot.

## First installation

First installation assumes a complete chip erase to restore SWD access.
**This destroys the factory loader, application, calibration and settings.**
There is no supported return to the stock firmware. Have both verified
images available before starting.

1. Confirm the 128 KiB GD32F103CBT6 target, stable board power, a compatible
   SWD programmer with reset and a USB data cable. Leave PA8 released and
   disconnect the battery under test. Compare the BIN sizes and SHA-256
   hashes with the release record for this build.
2. Use the programmer's GD32 recovery and erase procedure for first access.
   With the target held in reset or halted, program and verify each raw BIN
   at its own address. Use page-limited programming for the second file so
   it preserves the first. Leave pages 126 and 127 erased.

   | Image from the repository root | Destination | Reserved range |
   | --- | --- | --- |
   | `bootloader/build/hid_bootloader.bin` | `0x08000000` | Pages 0–12, 13 KiB |
   | `build/wm150.bin` | `0x08009000` | Pages 36–125, 90 KiB |

3. Boot from main flash. With a valid image and PA8 released, expect a
   versioned splash, the small meter layout and a CDC port. After the
   two-second splash, run `version` and `calib_view`. Both channels should
   show the [first-board references](bench-measurements.md#default-calibration)
   as measured, with both pages erased. Continue with the [first-board checks](#first-board-checks).

## Later updates and recovery

Use the matching [90 KiB HID v4 loader and Python updater](bootloader/README.md#updating-the-application).
Run `python -m pip install hidapi pyserial` in the updater's Python environment.
HID writes only the stamped application. It preserves both settings pages.
Replacing a loader,
including an earlier 57 KiB variant, is a separate SWD operation.

Disconnect the load and battery before updating. Close serial terminals
and leave PA8 released. With the interactive application running,
`.\flash.bat` automatically finds the CDC port and requests HID entry.
To select a port for an existing build, run
`python bootloader\py_tool\fw_update.py build\wm150.bin --port COM21`.
Stop CSV first. Reset the meter to exit PC STREAM MODE.

You can also [enter the loader](bootloader/README.md#entering-the-loader) yourself.

- **USB console** — At the interactive prompt, send `bootloader` and press
  Enter. The COM port disappears as the meter resets into USB HID. Leave
  PA8 released. The knob can stay at the desired running position.
- **Manual entry** — At reset hold PA8 high externally with PB0 at the low
  ADC end (mean ≤ 410) and PA4 below 2 V on the nominal scale. Release
  PA8 and return the knob to the desired position before upload completion.

**Earlier loaders need a separate SWD update** for CLI entry and for the
meter to start with PA8 held high. With an older loader, `bootloader` acts
like a normal reboot. `flash.bat` updates only the application.

The host has 10 seconds to configure HID before the meter resumes. Once
configured, the loader waits for an upload indefinitely. With one meter
connected in either interactive or HID mode, run this from the repository root.

```powershell
.\flash.bat
```

This runs `build.bat all` and uploads `build\wm150.bin` only if the build
succeeds. To flash a specific existing image without rebuilding, use
`.\flash.bat build\compact\wm150.bin`. Both paths use the Python HID updater
and require `hidapi`. Automatic console entry also requires `pyserial`.

A missing or invalid application selects HID recovery without the entry
checks or timeout. Retry a failed transfer from the beginning. There is
one slot, so an interrupted write can leave the meter in recovery until a
complete upload succeeds. If the loader itself is missing or cannot start,
restore the verified pair over SWD. Preserve the settings pages whenever
access permits. A chip erase loses them.

## USB serial console

Connect a USB data cable and open the application's CDC ACM port in a
serial terminal. Use 115200 baud, 8 data bits, no parity, one stop bit
and local echo off. Press Enter to see the prompt. CR, LF and CRLF work.

| Command | Result |
| --- | --- |
| `version` | Prints the same [version string](src/version.c) as the LCD splash screen. |
| `reboot` | Calls `NVIC_SystemReset()`. Reopen the port after the normal boot sequence. |
| `bootloader` | Reset into the HID updater once. Requires the matching loader. No flash writes. |
| `pwm 1500` | Override the knob with a pulse width in whole microseconds, from 900 through 2100. |
| `pwm -1` | Any negative integer returns control to the knob. |
| `help` or `help <command>` | List commands or show usage. |
| `layout` | Show the active layout, staged policy and saved policy. |
| `layout small` or `layout large` | Preview a size immediately. |
| `layout random` or `layout knob` | Stage a boot-time choice. Knob codes 2,048 and higher select large text. |
| `layout_save` | Save just the staged layout policy. |
| `slow_sample` | Report one second of paired voltage and current averages, raw ADC ranges and calibrated readings. |
| `calib_view` | Show working points, sources, unsaved edits and settings page health. |
| `calib_volt_zero` or `calib_curr_zero` | Capture zero while leaving A and B fixed. |
| `calib_volt_zero_shift` or `calib_curr_zero_shift` | Capture zero and shift existing A and B by the same ADC offset to preserve calibrated slopes. |
| `calib_volt_a <mV>` or `calib_volt_b <mV>` | Capture a voltage reference in integer millivolts. |
| `calib_curr_a <mA>` or `calib_curr_b <mA>` | Capture a current reference in integer milliamps. |
| `calib_volt_a_set <mV> <ADC>` or `calib_volt_b_set <mV> <ADC>` | Enter a recorded voltage reference and ADC average. |
| `calib_curr_a_set <mA> <ADC>` or `calib_curr_b_set <mA> <ADC>` | Enter a recorded current reference and ADC average. |
| `calib_clear <channel> <point>` | Remove `zero`, `a` or `b` from the working `volt` or `curr` calibration. |
| `calib_cancel` or `calib_save` | Discard or save just the calibration edits. |
| `calib_destroy` | Erase both settings pages, including the layout. Reboot to reselect factory current calibration or built-in defaults. |

The override survives USB disconnects and settings saves. Reboot restores
knob control. **Check the knob position before releasing the override.**
The next pulse can jump to the current filtered position. Stop CSV before
sending `pwm`. Both forms are blocked while `PWM OFF` is visible. Fast mode
holds the last command until reboot, including an output that is still off.

Wait for completion after a capture or save. Ordinary zero, A and B pause
servo pulses and collect 953 normal scans, 1,000 pairs at 10 kHz and
10,000 at 100 kHz. The meter resumes before replying. The PC receiver
uses fast calibration on channels with a captured zero and A or B.
Zero shift and manual references change only the normal meter points.
For [deferred calibration](cli-guide.md#record-a-sample-and-enter-the-reference-later),
`slow_sample` averages 9,524 scans without editing any points. Enter the
external reading in whole mV or mA followed by the corresponding ADC count.
Accepted edits apply immediately. Use `calib_save` to keep them after reboot.

The application uses the GigaDevice CDC example ID `28E9:018A` and product
string `GD32-CDC_ACM` for development. The device descriptor uses class
`02` and subclass `02` for [Windows Usbser.sys](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/usb-driver-installation-based-on-compatible-ids).
The [HID bootloader](bootloader/README.md) has its own USB identity. The
console accepts commands after the two-second splash.

## Logging and PC STREAM MODE

For the desktop plot, install the Python dependencies and try a simulated
load without connecting the meter.

```powershell
python -m pip install numpy PySide6 pyserial
python tools/usb_stream_rx.py --fake
```

**Check the servo before starting a real capture.** The meter holds the
last pulse and ignores the knob until MCU reset. Run
`python tools/usb_stream_rx.py` to detect the port automatically or
`python tools/usb_stream_rx.py COM5 --log run.csv` to choose a port and
record every pair. See the [desktop receiver guide](docs/fast-data-streaming.md#desktop-receiver)
for zoom, pan, PNG export, raw logging and reconnects.

Wait for the `> ` prompt and finish any pending capture or save. Interactive
commands echo. Read through the `OK\r\n` line before consuming payload.
While in CSV mode only complete stream starts and the matching stop act.
There is no echo, prompt or heading in a stream. The latest valid start
replaces the current CSV, finishes any row already being sent and discards
the open window. Each CSV start waits a full interval for its first row.

| Command | Output |
| --- | --- |
| `start_log`, `start_log 25`, `start_log 50`, `start_log 100` | Measurement CSV at the specified interval in milliseconds, default 100 |
| `start_adc` | Filtered 12-bit codes in scan order every 100 ms |
| `end_log` or `end_adc` | Stop the corresponding CSV and return `OK` and the prompt |
| `start_fast [Hz]` | Hold the last PWM command and send raw pairs until MCU reset |

Measurement rows contain `millis,avg_V,avg_A,min_V,max_V,min_A,max_A,charge_mAh,energy_Wh,pwm_us`.
Charge and energy are cumulative totals rounded to three decimal places.
The final field is the commanded servo pulse width in microseconds at the end of the window, or 0 when PWM is disabled.
The meter averages raw codes before calibration and integrates current
separately on every scan. ADC rows contain `millis,PA3,PA4,PA6,PA7,PB0`.
Both use ASCII with CRLF. The unsigned millisecond tick wraps at 2³².
A blocked reader extends the measurement window until emission or gets
the latest ADC snapshot. Timing restarts from that tick. Use gaps between CSV timestamps
to identify delayed or missing reports. A USB
reset, reconfiguration, suspend or detected port close ends CSV.

**Fast mode disables all commands, including `reboot`.** The screen stays
on `PC STREAM MODE` and the knob is ignored. Use a binary reader with
newline conversion and software flow control disabled. Any byte can occur.
After `OK\r\n`, read one [JSON header](fast-data-streaming.md#stream-header)
with the rate, channel timing, encoding and active calibration. The byte
immediately after its LF starts the binary stream. Each scan sends four bytes, with tags
in bits 7–6 in order 0, 1, 2, 3. The low six bits carry PA4 voltage low,
voltage high, PA6 current low and current high. Combine each low part with
its high part shifted left by six. There is no filtering or calibration.

Keep partial pairs between reads. On a tag mismatch look for the next
tag 0, including the current byte. A whole missing pair is undetectable.
The 480-pair queue drops new 15-pair blocks on overflow. Reopening the port resumes
fresh data without repeating the header or acknowledgement. After a detected DTR
close, raise DTR on reopen, send a byte or re-enumerate so a receive-only
client can resume. Fast mode discards all incoming bytes. Reset the MCU or remove
**all** power to exit. Battery power alone can keep the held pulse active.
See the [PC receiver guide](fast-data-streaming.md) for wire examples,
reconnect handling and a Python capture tool.

The default is **simultaneous dual ADC at 50 kHz per channel** (200,000 bytes/s). Pass a rate in Hz
with `start_fast`, for example `start_fast 25000`. All builds accept 10, 20,
25, 40, 50 and 100 kHz. The [build options](fast-data-streaming.md#firmware-builds)
select sequential or simultaneous sampling and the default for a bare command.
Only the experimental dual ADC build defaults to 200 kHz (800,000 bytes/s).
Read the actual selection and channel delay from the JSON header.

To [count pairs for ten minutes](fast-data-streaming.md#long-run-sample-count)
with pySerial installed, run `python tools/fast_stream_test.py COM5 --seconds 600`.
The tool reads the rate from the header. Add `--sample-rate 25000` to request
25 kHz on entry. To join a running 25 kHz stream, use `--attach --rate 25000`.
The `--rate` option sets only the comparison value.
The tool starts fast mode unless attaching. Check the servo position first.

## Build and test

To build a dual ADC image that defaults to 100 kHz,
run `build.bat WM_FAST_100KHZ=1 all test`. This writes `build/100khz/wm150.bin`.
Verify it with `python -B tools/check_release.py --100khz`. Combining this
option with `WM_COMPACT_FONTS=1` writes `build/compact/100khz/wm150.bin`
and requires both `--compact` and `--100khz` for verification.

Run `build.bat` on Windows or `make` with the ARM GNU toolchain on PATH.
The build uses Python 3 to stamp the exact application length and CRC32.
Set `PYTHON=python3` on the Make command line if needed.
The Windows wrapper can also locate the tools bundled with STM32CubeIDE.
The application selects a random boot image and displays it with the version
for two seconds. [splash.json](art/splash/splash.json) selects the resolution
and palette size for each image. See the [generation commands and size comparison](src/data/readme.md)
for the 320 × 240 and 160 × 120 modes with four or eight colors.

For smaller firmware, set `WM_COMPACT_FONTS` to `1` in
[`inc/wm_config.h`](inc/wm_config.h). This stores Roboto 16 at one bit
per pixel and expands it 4× for the large readings. The default `0` uses
antialiased Roboto 16 and native Roboto 64. Both builds retain the small
and large layout choices on the device.

To try the compact fonts without editing the header, run
`build.bat WM_COMPACT_FONTS=1 all test`. This writes
`build/compact/wm150.bin` separately from `build/wm150.bin` and saves
about 7.7 KiB of flash with the supplied artwork. After building the loader and
compact application, run `python -B tools/check_release.py --compact` to verify
that image. The checker prints the full application path before testing.

For a complete offline rebuild use GNU Make, Arm GCC and binutils on
PATH, a native C11 compiler (Clang by default, set `HOST_CC` to override),
Python 3 and Pillow for the artwork tests. From the repository root in
PowerShell run each command and check its exit code before continuing.

```powershell
.\bootloader\make_all.bat -B all test
.\build.bat -B all test
arm-none-eabi-size bootloader\build\hid_bootloader.elf build\wm150.elf
python -B -m unittest discover -s tests -p test_splash_generator.py
python -B -m unittest discover -s tests -p test_binary_fw_file_merge.py
python -B tools\check_release.py
Get-FileHash -Algorithm SHA256 -LiteralPath bootloader\build\hid_bootloader.bin,build\wm150.bin
```

The release checker compares the loader and both applications in BIN, HEX
and ELF form, checks the factory update layout, maps, vectors and memory
limits, validates the HID application stamp and replays
the Python uploader against the native loader for this image and a full
slot. No device or HID driver is needed. `make test-cli` runs just the
combined USB, runtime, servo and display simulation.

## Firmware files

### Release package

Run `gen_release.bat` from the repository root to rebuild the loader and
application and populate the ignored `release\` directory. The script
uses a 50 kHz dual ADC application and keeps its objects in `build/release/`
and `bootloader/build/release/`. It does not access hardware.

| File | Use |
| --- | --- |
| `fw-wm150-bootld-and-app.hex` | Flash both images by SWD. The HEX omits calibration and settings pages. A full-chip erase still removes them. |
| `fw-wm150-app.bin` | Application only. The same bytes appear in the combined HEX. |
| `app.upg` | Identical copy of `fw-wm150-app.bin` under the filename expected by the factory loader on the `Toolkit` USB drive. |
| `fw_update.py` | Run `python fw_update.py fw-wm150-app.bin` for HID v4 updates. Requires hidapi and pyserial. |
| `usb_stream_rx.py` | PC stream viewer. Requires NumPy, PySide6 and pyserial. |

The release BIN uses the original application base, the smaller splash
collection and the 58,212-byte size budget. It retains the HID v4 header
and `bootloader` command. The reset vector points to Thumb code at
`0x08009118` to leave room for the header and PA8 marker. Use with the
original ToolkitRC loader assumes it follows the vector and accepts that
layout. **Factory loader compatibility remains unverified.** The separate
`build/app.upg` below follows the manufacturer's observed reset address.

### Individual builds

Paths are relative to the repository root. Each build produces a raw BIN
and an Intel HEX with the flash addresses included.

| Build | Output files | Flash base |
| --- | --- | --- |
| `bootloader\make_all.bat` | `bootloader/build/hid_bootloader.bin`, `.hex` | `0x08000000` |
| `build.bat` | `build/wm150.bin`, `.hex` for HID v4 | `0x08009000` |
| `build.bat` or `build.bat factory` | `build/app.upg`, `build/wm150-factory.bin`, `.hex` for the original loader | `0x08009000` |
| `src\demos\build.bat` | `build/demos/wm150-demo.bin`, `.hex` for HID v4 | `0x08009000` |

### Factory update

`app.upg` is a byte-for-byte copy of `wm150-factory.bin`. It follows the
observed ToolkitRC WM150 v1.3 update layout with a Thumb reset vector of
`0x08009105`. The linker caps it at the supplied update's 58,212 bytes.
The original loader's actual size limit and acceptance checks are unknown.
**Installation through the original loader remains unverified.**

The factory build keeps the selected fonts and sampling rate. It stores all
five splashes at 160 × 120 and doubles them on display. It omits the HID v4
image header, PA8 handoff marker and `bootloader` command. The application
still checks PA8 before starting servo pulses. Use the stamped `wm150.bin`
for `flash.bat` and HID updates.

### Combined HEX for a programmer

Build the HID loader and application first. Run
`python tools\binary_fw_file_merge.py` to produce `build/wm150-combined.hex`.
Each input accepts BIN or Intel HEX independently. For example, to include
the photo firmware, run

```powershell
python tools\binary_fw_file_merge.py -b bootloader\build\hid_bootloader.hex -a build\demos\wm150-demo.bin -o build\demo-combined.hex
```

The tool checks each image's address range and the application's HID stamp
and CRC. It rejects factory images because the HID loader requires that stamp.
The combined file omits the gap between images and both settings pages.
An external programmer's full-chip erase still removes those pages.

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

A valid saved record always wins, including points you cleared. Boot can repair
a damaged mirror from a valid one. Without a usable record, the meter uses
the small layout and the first-board voltage references at zero and
[24.182 V for sequential builds](bench-measurements.md#default-calibration)
or [24.186 V for dual ADC builds](bench-measurements.md#dual-adc-calibration).
It reads the original 0, 5 and 10 A points from
`0x08003400` if the record is complete and valid for this board. Otherwise
it uses the built-in 0, 1 and 5 A points. Values above the highest references
are extrapolated. These selections stay in RAM until an explicit save.
The application never writes the factory page.

To replace the current references, clear B first with `calib_clear curr b`
if your new A would reach or exceed B. Clear A too if the new zero would
reach A. Clearing both A and B restores the nominal slope for voltage
(19.875 V per 1,536 counts) or the 160 A full-scale rule for current.
Use `calib_save` to keep edits through a reboot.

`calib_view` reports page health. A conflict or newer settings format
blocks saves. Record both pages before choosing an explicit reset with
`calib_destroy` and rebooting. A failed save can leave the new backup
valid, so check the active generation and mirrors after reboot.

## First-board checks

The [bench record](docs/bench-measurements.md) covers the completed checks. Use the list below for the remaining work and repeat tests.

1. Check loader handoff, blank boot, splash timing, CDC enumeration,
   HID update with saved settings and reset recovery. Time a settings
   save and verify the acquisition gap, excluded charge and PWM hold.
2. Scope PA8 with the load disconnected. Hold it high through application
   startup with the knob centered. Check for red `PWM OFF`, then release
   PA8 and verify at least 20 ms low before the first pulse. Check 20 ms
   framing, direction, endpoints, response, hold across fast entry and
   USB loss, and reboot. Force a normal ADC interruption. Confirm low
   output and red `PWM OFF` persist through recovery. Measure ADC periods,
   settling, offsets, voltage and current accuracy and charge drift.
3. Combine 25 ms logging, plot changes and knob motion. Check silence,
   stable PWM, both layouts, 10 Hz drawing, LCD DMA and USB response.
   Measure worst interrupt latency and duration, missed scans and stack
   high-water use.
4. In fast mode check the static screen, channel order and raw values.
   Measure pairs/s and packets/s over a long capture against an independent
   scan count. Stall the reader and inspect internal drops. Verify commands
   and reconnects leave the mode unchanged, then reboot to the meter.
