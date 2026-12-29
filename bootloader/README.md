# WM150 HID bootloader for GD32F103CBT6

The WM150 firmware uses the local GigaDevice CMSIS, standard peripheral drivers
and USBD register definitions. The original STM32 notes below are retained for
reference. Their Blue Pill pin assignments, flash offsets, linker script and
high-density build commands do not apply to the WM150.

Start with the [first installation and recovery instructions](../README.md#first-installation).
The [release record](../docs/new-firmware-impl/04-streaming-and-release.md#release-record)
identifies the matching loader and application. The build, test and
release checks are offline. The update procedure below programs hardware.

## Change log

### 2026-12-27 · Automatic entry from the Python updater

- Detect the running application or accept `--port COM21`, verify the CLI
  command and request HID entry. Use `--hid-only` for manual recovery.

### 2026-12-27 · CLI entry

- Added a one-shot SRAM request for the application command `bootloader`.
  Existing HID v4 uploads and manual entry still work. Install this loader
  separately over SWD to enable the command.

### 2026-12-27 · Optional HID screen

- Show [boot.png](../art/boot.png) on entry to HID mode and in recovery.
  Normal application boots skip all loader LCD setup. The loader starts
  USB first and keeps the original enumeration deadline.
- Added `WM_BOOT_SCREEN` in [Inc/config.h](Inc/config.h). The screen and
  buzzer are enabled by default and can be disabled independently.

### 2026-12-27 · Optional bootloader beeps

- Added a 200 ms beep on entry to HID mode (including recovery), on each
  accepted START, and after FINISH successfully verifies the installed image.
  A normal application boot stays silent. USB bus resets and rejected commands
  do not trigger tones.
- The default build enables feedback. Set `WM_BOOT_BEEPS` to `0` in
  [Inc/config.h](Inc/config.h) to disable it, or build a separate silent image
  with `./make_all.bat WM_BOOT_BEEPS=0 all test` from this directory.
  The separate image is `build/silent/hid_bootloader.bin`. Changing the
  bootloader requires a separate programming step. HID updates only the app.

### 2026-12-26 · 90 KiB application slot

- Extended the application through page 125 to accommodate the splash
  collection. The base, header and HID v4 protocol are unchanged. The
  loader still preserves page 13 and the last two pages.
- Images larger than 57 KiB require this loader and its matching Python
  updater. Install the loader separately before using HID for those images.
  A full 90 KiB hardware CRC scan should take about 3.2–5.1 ms at 72 MHz,
  pending measurement on the board.

### 2026-12-25 · HID v4

- The loader now uses the GD32 hardware CRC unit with the same image
  format and Python checksum. At 72 MHz, one boot scan is estimated at
  1.2–1.9 ms for 33 KiB or 2.0–3.3 ms for the full 57 KiB. These are
  estimates pending hardware measurement.
- The loader leaves the 72 MHz PLL running at application handoff.
  [SystemInit](../src/platform/system_clock.c) checks the oscillator,
  active source, dividers and flash wait states before reusing the clock.
  It configures the clock from IRC8M if those checks fail.
- Commands, data and acknowledgements now use distinct HID report IDs.
  Each attempt gets a fresh session ID. START discards a partial page
  at any point, including immediately
  before the last chunk. Retrying no longer requires a USB reset.
- Numbered pages and chunks detect duplicate, missing and out-of-order
  data. The updater checks the session and page in every acknowledgement.
- The application build embeds the target, byte length and CRC32. The
  updater rejects truncated or damaged files before opening USB. The
  loader checks the flash contents before committing the vectors and
  repeats the check on every boot. Reset follows the final acknowledgement.
- **Compatibility break.** Use the v4 loader, the Python updater and a
  freshly built application together. The v3 protocol, upstream `cli/`
  tool, stock update and older unstamped binaries are incompatible with
  v4. An unstamped application enters recovery. The HID updater writes
  only the application, so replacing an older loader requires a separate
  programming step. Preserve the calibration and settings pages.

## Build and test

From this directory on Windows, run `./make_all.bat` in PowerShell or
`make_all.bat` in Command Prompt. The batch file looks for GNU Make and Arm
GCC on PATH, then in STM32CubeIDE 1.14.1. Set `STM32CUBEIDE_DIR` to the
directory containing `plugins` for another installation. With those tools
already on PATH, `make` builds the same firmware.

The build produces `build/hid_bootloader.bin`, `.hex`, `.elf` and `.map`.
Run `make test` (or `./make_all.bat test`) with native Clang and Python 3
to run the firmware and updater tests. Override `HOST_CC` or `PYTHON` as
needed. These tests cover the voltage cutoff, enumeration, sequence errors,
interrupted writes and CRC checks using simulated peripherals. They do not
exercise physical USB signalling, clock startup or the analog inputs.

### Boot screen

The 80×80 icon starts at X = 120, Y = 80 on a black 320×240 canvas. The
loader links the application's [LCD initialization](../src/screen/lcd.c) and
[row decoder](../src/screen/splash_decoder.c) with just one image. SPI1 sends
the frame once, then the panel retains it during the upload. USB interrupts
stay enabled. A stalled SPI transfer abandons the drawing attempt.

To replace the icon, change `art/boot.png`, then run
`python -B tools/splash_generator.py --boot` from the repository root or
`./make_all.bat boot-art` from this directory. This requires Pillow and
regenerates only [Src/boot_art.c](Src/boot_art.c). Normal builds use that
file directly. The generator shrinks oversized images to fit and centers
smaller ones without enlarging them. It uses eight RGB565 colors, a minimum
palette distance of 48 and the same RLE format as the application.

To omit the screen, set `WM_BOOT_SCREEN` to `0` or run
`./make_all.bat WM_BOOT_SCREEN=0 all test` for a separate build. Add
`WM_BOOT_BEEPS=0` to disable sound too. The following sizes are for the
supplied icon and the 13,312-byte loader slot.

| Screen | Beeps | Output directory | Flash used | Flash free |
| --- | --- | --- | ---: | ---: |
| On | On | `build/` | 12,028 B | 1,284 B |
| On | Off | `build/silent/` | 11,532 B | 1,780 B |
| Off | On | `build/no-screen/` | 7,396 B | 5,916 B |
| Off | Off | `build/silent/no-screen/` | 6,812 B | 6,500 B |

With sound enabled the screen adds 4,632 bytes of flash. The image record
uses 3,530 bytes. The descriptor, LCD code, decoder and integration use
the remaining 1,102 bytes. Static RAM increases by 644 bytes, including
one 640-byte RGB565 row.

### Checking the buzzer

Check PB11 for a 2 kHz, 50% duty waveform on entering the loader, starting a
transfer and committing a valid image. TIMER1 channel 3 drives PB11 while
TIMER2 measures elapsed time. The foreground checks the 200 ms deadline on
wake-up, so a flash operation spanning that deadline can extend a beep until
the next poll. A 50 ms gap separates closely spaced tones. Up to two events
can wait behind the active tone. Further rapid retries share the queued tones.

USB enumeration, page writes and acknowledgements proceed during playback.
The last tone can overlap the FINISH acknowledgement. Reset waits for both
the acknowledgement and playback to finish. Check for silence on a failed
commit and a low PB11 at application handoff after an enumeration timeout.

## Updating the application

From the **repository root**, build the application and install the updater
dependencies once per Python environment.

```powershell
.\build.bat
python -m pip install hidapi pyserial
```

Disconnect the load and battery, release PA8 and close any serial terminal.
With the meter connected by USB, run the updater with the application BIN.

```powershell
python bootloader\py_tool\fw_update.py build\wm150.bin
```

After validating the BIN, the updater looks for a single application CDC
port (`28E9:018A`). It checks `help bootloader`, sends `bootloader` and waits
up to 10 seconds for HID. Stop CSV first. PC STREAM MODE requires a reset.
Select a port explicitly if more than one matches.

```powershell
python bootloader\py_tool\fw_update.py build\wm150.bin --port COM21
```

If the meter is already in HID mode, omit the port. If both a loader and
an application are present, automatic selection stops because the loader
has no serial number. For [manual entry](#entering-the-loader) or recovery
without pyserial, skip CDC entirely with the following command.

```powershell
python bootloader\py_tool\fw_update.py build\wm150.bin --hid-only
```

The tool looks for one `WM150 HID Bootloader v4` with USB ID `1209:BEBA`
and device release `0x0400`. It reports success after receiving the FINISH
acknowledgement. If interrupted, run the same command again while the loader
is active. The new transfer starts at page zero. There is only one application
slot. After the first page is erased, recovery requires a complete upload.

## Entering the loader

### From the USB console

With the updated application and loader installed, disconnect the load and
battery and type `bootloader` at the interactive CDC prompt. Stop CSV first.
Fast mode ignores commands until reset. The COM port closes on reset and
the loader starts HID without testing PA8, PB0 or PA4. The same 10-second
enumeration timeout applies as for manual entry. Once configured, the
loader waits for the updater until upload completion or reset.

Both linker scripts reserve `0x20000000`–`0x20000007` outside initialized
data and BSS. The application writes `HID4` and its bitwise complement
to these SRAM words before `NVIC_SystemReset()`. The loader accepts the
pair only on a software reset and clears the words and reset flags on
every boot. A timeout or post-upload reset cannot replay the request.
No flash erase or write is needed for entry.

### Manual entry

1. Disconnect the battery under test and connect the WM150 to a USB data
   host. The loader samples **PA8** as an input with a weak pull-down.
   Hold it high externally at reset.
2. Set the knob to its **low ADC** end before reset. This corresponds to the
   **long PWM pulse** end in the application. The default threshold is a mean
   of 410 or less across 64 samples of PB0 (ADC0 channel 8, 12 bits).
3. Reset and wait for **WM150 HID Bootloader v4** (`1209:BEBA`). Release PA8
   and return the knob to the desired running position before the upload
   finishes. A successful transfer resets the MCU.

With a valid application, the loader also measures the main battery input
on **PA4** (ADC0 channel 4). It sums 64 samples and applies the nominal
voltage scale independently of the saved application calibration.
**Below 2.000 V** it assumes USB power. At 2.000 V or above,
or if ADC sampling fails, it skips the USB wait.

When all three checks pass or the CLI requests entry, the host has **10 seconds** to complete
`SET_CONFIGURATION(1)`. USB resets and descriptor requests alone do not
extend this deadline. Once configured, the loader waits for an upload
without a time limit. Missing or invalid vectors, an invalid header or a
CRC mismatch select recovery, which bypasses the entry checks and timeout.

On normal boot or timeout, PA8 remains an input. A validated image with
the four ASCII bytes `PA8?` at offset `0x114`, immediately after the HID
header, checks PA8 itself. The marker is covered by the image CRC. This
lets the meter show red `PWM OFF` until PA8 reads low for one servo frame.
For images without the marker the loader waits for PA8 to go low before
handoff, since older firmware can drive the pin immediately.

The clock setup assumes an 8 MHz crystal, a 72 MHz PLL and a 48 MHz USB
clock. USB uses PA11 (D-) and PA12 (D+). The board must provide the D+
pull-up. No separate pull-up enable pin is driven. The wiring and knob
threshold need bench verification. To adjust the threshold, rebuild with
`make -B WM_BOOT_KNOB_MAX_ADC=410` using the measured value.

## Flash and transfer format

| Region | Start | End (exclusive) | Firmware behavior |
| --- | --- | --- | --- |
| Loader | `0x08000000` | `0x08003400` | Linker limit of 13 KiB |
| Unused former factory and reserved pages | `0x08003400` | `0x08009000` | Preserved |
| Application | `0x08009000` | `0x0801F800` | 90 writable pages of 1 KiB |
| Settings | `0x0801F800` | `0x08020000` | Preserved |

The loader itself links at the reset base. HID accepts a **stamped application**
linked at `0x08009000`, with its initial stack and Thumb reset vectors at the
start. The 90 KiB limit follows the WM150 application linker and flash map.
The loader never performs a mass erase or writes option bytes. Its range
checks apply to HID uploads only. An external programmer can still erase
calibration when replacing the loader.

### Application header

The linker reserves 16 bytes at file offset `0x104` (address `0x08009104`),
immediately after the 65 interrupt vectors. All integers are little-endian.

| File offset | Size | Contents |
| --- | --- | --- |
| `0x104` | 4 | ASCII `WMF1` format identifier |
| `0x108` | 4 | ASCII `W150` target identifier |
| `0x10C` | 4 | Exact BIN length, including vectors and header |
| `0x110` | 4 | CRC-32/ISO-HDLC, compatible with Python `zlib.crc32` |

The linker supplies the expected length. `py_tool/stamp_image.py` checks it
against the ELF load image and updates the ELF before the build extracts
the final BIN. Compute CRC32 over the exact image with bytes `0x110–0x113`
set to zero. Exclude transport and erase-page padding. CRC32 detects
accidental corruption and provides no proof of firmware origin.

### HID v4 reports

Each report includes its ID in byte 0. Bytes 4–7 contain the same nonzero
32-bit session ID throughout one attempt. The host sends 64-byte output
reports using SET_REPORT on EP0 with `wValue = 0x0200 | report ID`.
The loader returns 8-byte acknowledgements on interrupt IN endpoint `0x81`.

| Report | Byte 0 | Byte 1 | Byte 2 | Byte 3 | Bytes 8–63 |
| --- | --- | --- | --- | --- | --- |
| Command | 1 | START = 1, FINISH = 2 | 4 | 0 | Exact 16-byte application header, then 40 zero bytes |
| Data | 2 | Page index | Chunk index | Payload length | Up to 56 bytes, padded with `0xFF` |
| ACK | 3 | START = 1, FINISH = 2, page = 3 | Page index or `0xFF` for commands | 4 | No payload |

1. Send START and wait for its ACK. The loader validates the header and
   clears previous transfer state without erasing flash.
2. Send pages in order, beginning at zero. Restart chunk numbering at zero
   for each page. A full page has 18 chunks of 56 bytes and a final chunk
   of 16 bytes. Send only the declared image bytes on the last page. The
   loader fills the unused flash tail with `0xFF`. Wait for each page ACK
   before sending the next page. Invalid reports stall EP0 and abort the
   transfer. Restart with START after an error.
3. Send FINISH with the same session and header. The loader checks the
   byte count and CRC32 using flash readback and the two withheld vectors.
   It programs the reset vector, commits the stack pointer last, verifies
   the installed image, then sends the FINISH ACK. The MCU resets once
   that interrupt IN transfer and any queued tones finish.

---

Original STM32_HID_bootloader documentation
=============

## Notice

This software is experimental and a work in progress. Under no circumstances should these files be used in relation to any critical system(s). Use of these files is at your own risk.

## THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.


## Summary
This is a driverless (no USB drivers needed, even on Windows) USB HID bootloader
for **STM32F10x** and **STM32F4xx** devices. 

It doesn't use ST libraries since they are bloated and buggy. Only CMSIS and
some required system files and macros have been used from ST provided SDK.

This allowed for a very small bootloader ~~4 KB~~ **2 KB** on `STM32F10x` devices. On `STM32F4xx` devices there is no point to make the bootloader much smaller than 16 KB because the first flash page is already 16 KB.


This repo is based on **bootsector's**  [stm32-hid-bootloader](https://github.com/bootsector/stm32-hid-bootloader) repository but is customized to follows the [Arduino_Core_STM32](https://github.com/stm32duino/Arduino_Core_STM32) Core requirements. The source files (Bootloader and CLI) can be compiled on ***Windows***, ***Linux*** or ***Mac***.


For your convenience, you can find [here](https://github.com/Serasidis/STM32_HID_Bootloader/releases) the **hid-flash** tool for these three platforms and the F1 and F4 firmware binaries. 

## Installing the HID bootloader to STM32 devices

### (ST-Link version)

1. Download the [latest HID Bootloader](https://github.com/Serasidis/STM32_HID_Bootloader/releases) release
2. Download the [texane stlink](https://github.com/texane/stlink/releases/tag/1.3.0) according to your operating system (Windows, MacOSX, Linux)
3. Extract the texane stlink to your hard disk. You will need the file ```st-flash``` (it is into the bin folder).
4. Copy into that folder the HID Bootloader file (xxx.bin) according to your board. e.g. ```hid_generic_pc13.bin``` file is for **BluePill** board, ```hid_maple_mini.bin``` is for **Maple Mini** board etc. The on-board LED is connectet to the PC13 pin.
5. Connect ```BOOT-0``` and ```BOOT-1``` pins (or on-board jumpers) to GND ('0' on BluePill board) 
6. Type on Windows CMD (or Linux terminal) ```st-flash.exe write hid_generic_pc13.bin 0x8000000``` for programming the HID Bootloader firmware to a **BluePill** board.
7. Apply the ```Arduino_STM32_patch``` from [here](https://github.com/Serasidis/STM32_HID_Bootloader) in case of using Roger's Core (select the zip file according to your Operating System). 
8. Select from Arduino IDE ```Tools > Board > [your_stm32_board]```
9. Select  ```Tools > Upload method > HID Bootloader 2.1``` or newer 
10. You are ready !

Normally, both ```BOOT-0``` and ```BOOT-1``` must be connected to '0'. If you connect ```BOOT-1``` pin to 3.3V (or '1' on BluePill boards), the board will stay in HID Bootloader mode.  
  

### (Serial Dongle version)

1. Download the [latest HID Bootloader](https://github.com/Serasidis/STM32_HID_Bootloader/releases) release
2. Download the [stm32flash](https://github.com/rogerclarkmelbourne/Arduino_STM32/tree/master/tools) from Roger's Clark Github repo.
3. Extract the stm32flash to your hard disk.
4. Copy into that folder the HID Bootloader file (xxx.bin) according to your board. e.g. ```hid_generic_pc13.bin``` file is for **BluePill** board, ```hid_maple_mini.bin``` is for **Maple Mini** board etc The on-board LED is connectet to the PC13 pin.
5. Set ```BOOT-0``` pin to '1' (3.3V) and reset the board
6. Type on Windows CMD (or Linux terminal) ```stm32flash.exe -g 0x8000000 -b 115200 -w hid_generic_pc13.bin COM2 ``` or ```stm32flash -g 0x8000000 -b 115200 -w hid_generic_pc13.bin /dev/ttyS0``` for programming the HID Bootloader firmware to a **BluePill** board.
7. Apply the ```Arduino_STM32_patch``` from [here](https://github.com/Serasidis/STM32_HID_Bootloader) in case of using Roger's Core (select the zip file according to your Operating System). 
8. Select from Arduino IDE ```Tools > Board > [your_stm32_board]```
9. Select  ```Tools > Upload method > HID Bootloader 2.1``` or newer 
10. You are ready !

## CLI folder

`cli` folder contains the source code for creating the command line tool **hid-flash** tool. 
This bootloader should't have any compiler restrictions, so it should work with
any GCC ARM toolchain version (latest is always recommended!). Just run 'make' on that folder.

The `hid-flash` binary tool (executable) is also included in the [latest HID Bootloader](https://github.com/Serasidis/STM32_HID_Bootloader/releases) release

### Linux udev setup:

To use the HID bootloader without root permissions the following udev rule needs to be installed to the `/etc/udev/rules.d/99-stm32_hid_bl.rules`

```
# STM32_HID_bootloader
ATTRS{idProduct}=="beba", ATTRS{idVendor}=="1209", MODE:="666" 
```

You might need to reboot or run ```udevadm control --reload-rules``` and replug your device to use it as a normal user after installing.


### Windows examples:

```[YOUR_HDD_PATH]\STM32_HID_bootloader\cli>make clean``` Clears the previous generated files
```[YOUR_HDD_PATH]\STM32_HID_bootloader\cli>make``` Creates the **hid-flash.exe** file


## Bootloader folder
`bootloader` folder contains the source code for creating the **hid_bootloader.bin** file that is burned into the STM32F103 flash memory. Currently, only **STM32F103** MCU is supported. Making the ***hid_bootloader.bin***

### Examples:
***STM32F10x***

```[YOUR_HDD_PATH]\STM32_HID_bootloader\bootloader\F1>make clean``` Clears the previous generated files
```[YOUR_HDD_PATH]\STM32_HID_bootloader\bootloader\F1>make generic-pc13``` Creates the **hid_bootloader.bin** file, assigning the LED to pin PC13. Edit the ***make_all.bat*** file to see all supported pin options.


If you want to use a ***High Density Device*** such as ***STM32F103RCT6**, then you have to add an extra argument to the ```make``` command.

**Example:** ```[YOUR_HDD_PATH]\STM32_HID_bootloader\bootloader\F1>make generic-pd2 PAGE_SIZE=2048``` Creates the **hid_bootloader.bin** file, assigning the LED to pin PD2. Edit the ***make_all_hd.bat*** file to see all supported pin options.



***STM32F4xx***

```[YOUR_HDD_PATH]\STM32_HID_bootloader\bootloader\F4>make clean``` Clears the previous generated files
```[YOUR_HDD_PATH]\STM32_HID_bootloader\bootloader\F4>make``` Creates the **hid_bootloader.bin** file

After compiling, the binary file can be found in:

```[YOUR_HDD_PATH]\STM32_HID_bootloader\bootloader\F4\build\hid_bootloader.bin```

### Screenshot

<p align="center">
<img src="pictures/Arduino_IDE_1_8_9.PNG">
</p>
