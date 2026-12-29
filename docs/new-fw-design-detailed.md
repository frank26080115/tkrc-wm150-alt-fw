# WM150 application firmware implementation plan

**Status — Implementation baseline, 26 December 2026.** Target the ToolkitRC WM150 with a GD32F103CBT6, a 320 × 240 LCD, one rotary potentiometer, a servo signal output and USB device support. This plan supersedes the short design brief. It describes the target behavior and the changes needed from the current v2.0 application.

The meter measures battery voltage and load current, calculates power, accumulates charge and energy, plots recent measurements, generates a servo pulse from the knob, and streams measurements to a PC over USB. `start_fast` dedicates the unit to raw two-channel acquisition in **PC STREAM MODE until the MCU reboots**. A slow LCD or disconnected PC must never set the measurement rate.

**First installation assumes a complete chip erase to regain SWD access.** Plan for loss of the original loader, application, calibration and settings. There is no pre-erase test or data recovery step. Until the new loader and application are installed, only host tests, builds and static checks are possible. All board timings and analog performance figures below are estimates.

[Decisions](#1-confirmed-decisions) · [Hardware and startup](#2-target-and-execution-model) · [Splash](#boot-splash) · [Sampling](#3-acquisition-filtering-and-timekeeping) · [Calibration math](#4-calibration-and-measurement-arithmetic) · [Servo](#5-servo-pulse-generation) · [Screen](#6-display-and-rendering) · [USB and commands](#7-usb-console-logging-and-calibration) · [Storage](#8-non-volatile-storage-and-recovery) · [Flash expansion](#flash-expansion) · [Work packages and tests](#9-implementation-sequence-and-verification)

## 1. Confirmed decisions

D1–D10 are agreed requirements. **Proposed** details describe implementation choices that can still change. Keep those choices separate from the requirements when writing tests.

| ID | Confirmed requirement |
| --- | --- |
| [**D1**](#memory-ownership) | Reserve pages 126 and 127 for settings. Read surviving factory current calibration from page 13. No stock operating configuration migration or downgrade support. |
| [**D2**](#conversion-model) | Use integer mA for current and integer mV for voltage calibration references. |
| [**D3**](#conversion-model) | Prefer saved settings, then factory current calibration, then first-board references. Clearing all points restores the nominal 0 to 160 A conversion. |
| [**D4**](#5-servo-pulse-generation) | Retain the original knob direction and adjustable 10% and 90% endpoint seeds. On normal-mode ADC failure or a detected PWM generation failure, disable PWM until MCU reboot and show the servo readout in red. |
| [**D5**](#scan-definition) | One DMA round is one complete scan. Start with five inputs. [PC STREAM MODE](#pc-stream-mode) uses only PA4 and PA6, sends tagged raw ADC codes with no low-pass filter, shows a static label, ignores the knob and repeats the last pulse width. |
| [**D6**](#time-and-amplitude-mapping) | One X pixel represents one stored sample per trace. Visible duration follows the available width. |
| [**D7**](#layout-selection-and-text) | Keep the divider at X = 120 and cap power fill at 199 pixels. Clip traces at the highest scale while keeping numeric readings visible. |
| [**D8**](#measurement-csv) | Average raw ADC codes before calibration. CSV output may stall. Timestamp each measurement row at emission and close its window at that instant. |
| [**D9**](#console-and-stream-states) | Only one stream runs at a time. The latest valid start wins while the command parser is active. Accepting `start_fast` disables command processing until MCU reboot. There is no stop command for fast mode. |
| [**D10**](#startup-and-ownership) | Remove the low-voltage alarm. Keep the tone API but run silently in all modes. Select a [random full-screen splash](#boot-splash) on boot and display it for two seconds. Short acquisition gaps during flash saves are acceptable. |

### Follow-up before release

- **Servo checks.** Verify the [fault timeout and shutdown](#5-servo-pulse-generation) on the bench. Confirm the servo readout stays red and PA8 stays low after ADC recovery.
- **Bench checks.** Verify voltage scaling, knob settling during the splash, endpoint travel, filter response and sustained fast-stream throughput on the first programmed unit. Section 9 lists the acceptance tests.

## 2. Target and execution model

### Hardware and compatibility

| Resource | Contract |
| --- | --- |
| Processor | Cortex-M3, 72 MHz from an 8 MHz crystal. AHB/APB1/APB2 run at 72/36/72 MHz. Use fixed-point arithmetic in the acquisition interrupt. |
| Memory | 128 KiB internal flash in 1 KiB erase pages, 20 KiB SRAM. The current application slot is 90 KiB. Section 8 gives the limits for a relocated build. |
| Boot | The current HID v4 loader jumps to `0x08009000`. A relocated build needs the matching loader. Retain clock validation and reuse, relocated vectors, the 16-byte `WMF1` / `W150` length and CRC header at image offset `0x104`, and the stamped binary build. |
| ADC | 12-bit, 12 MHz, DMA0 channel 0. ADC0 scans continuously in meter mode. TIMER2 triggers each fast pair on ADC0 alone or ADC0 and ADC1 in parallel. |
| Servo | PA8, TIMER0 channel 0, 1 MHz counter, 20 ms period. The bootloader uses PA8 as an input before handoff. |
| Display | Landscape RGB565. SPI1 at 18 MHz, 16-bit words, PB13 clock, PB15 data out, PB12 active-low chip select, PB2 command/data. PB14 is configured as input. DMA0 channel 4 is the proposed TX channel. Verify sustained writes on the board. |
| USB | Dedicated USBD peripheral at 48 MHz, PA11 D− and PA12 D+. Application CDC ACM virtual serial port, 64-byte bulk packets. Bootloader HID is a separate interface used during boot. |
| Tones | Keep PB11 inactive. Retain the tone generator in source for future use. Leave tone scheduling and its TIMER2 interrupts disabled. |

### Startup and ownership

1. Validate the inherited clock configuration or establish it on standalone reset. Start the application millisecond clock and board peripherals. Preserve the USB detach and reattach sequence so a host can switch from HID to CDC.
2. Read both settings pages. Resolve recovery and [select calibration](#blank-device-behavior) before sampling. Restrict runtime settings writes to pages 126 and 127. An erased unit must reach the meter without operator input.
3. Prepare the display and the stopped servo timer. Calibrate the ADC peripheral, arm circular DMA and start with the full scan table. Seed filters from the first complete scan. Establish the measurement time origin, publish the first snapshot and begin checking PA8 as specified in section 5.
4. Capture the first full scan, including raw PB0, and seed the global random number generator. Select and render the splash. Keep acquisition, servo and USB running during the two-second presentation. Resolve the [font policy](#layout-selection-and-text) once at the end of the splash, allowing the knob voltage to settle before sampling it for the layout. **Proposed** sequencing is to accept commands after the two-second presentation.
5. In meter mode, service the CLI, calibration requests, display and USB cooperatively. After accepting `start_fast`, transfer control to a dedicated acquisition loop that never invokes the CLI again. Both loops may sleep between interrupts when idle.

| Execution context | Owns | Constraints |
| --- | --- | --- |
| ADC DMA interrupt | Scan sequence. In meter mode, filters, statistics, charge, paired history, knob tracking and timer compare updates. In PC STREAM MODE, capture voltage/current pairs for USB. | Bounded work. No strings, allocation, display calls, flash writes or host waits. |
| SysTick | Monotonic 32-bit millisecond tick | Remove the old 1 ms measurement and integration call. |
| USB and LCD interrupts | Endpoint state and transfer completions respectively | Hand data or completion flags to foreground code. Never parse commands in an interrupt. |
| Foreground | Settings, calibration calculations, scan requests, CLI, logging boundaries, CSV formatting, rendering and bus ownership | Never modify an active ADC input buffer or in-flight LCD or USB buffer. |

**Proposed.** In meter mode publish a coherent snapshot with sequence, timestamp, scan table, fresh channel mask, filtered readings, calibration revision, charge and pulse width. Use a short interrupt-masked copy or a validated sequence counter. A 64-bit charge read requires a coherent snapshot on this 32-bit core. Publish prepared calibration coefficients at a scan boundary. Keep USB critical sections and display handoffs short enough to service fast ADC DMA.

**D10 — Sound and display.** Remove voltage threshold checks, debounce state, alarm scheduling and associated configuration. PA3 remains available for diagnostics. Its physical source is unconfirmed. The bootloader's separate voltage check for USB entry is unchanged. **The application is silent throughout.** Keep the general tone generator and sequence API available in source. No boot, measurement, calibration, USB, save or fault path may start a tone. Keep the buzzer output inactive from initialization onward. Remove the servo arming prompt, knob warning, alternating Wh field, analog needle and three legacy power bars.

### Boot splash

The [splash-screen specification](fw-design-splash-screen.md) defines the presentation and default compression. The source artwork in `art/splash/` currently comprises `splash_1.png` through `splash_5.png`, each 320 × 240. See the [generation commands and measured sizes](../src/data/readme.md) for all four storage modes.

1. Take the least significant bit of **each of the five raw conversions in the first full scan**. Assign PA3, PA4, PA6, PA7 and PB0 to seed bits 0 through 4 respectively. Seed the global pseudorandom generator once, then select one image from the compiled collection. There are only 32 possible seeds and repeats are expected. Handle seed zero. For a single image use index 0. For an empty collection fall back to black with the version.
2. Render the selected 320 × 240 image, generally on a black background. Then draw the application version from `src/version.c` in white at the top right using UNSCII 8 with a two-pixel margin. Derive X from the actual string length.
3. Keep the completed image and version visible for **2,000 ms** before switching to the meter. Use a nonblocking deadline. Measure from completion of the overlay so decoding and SPI time do not shorten the presentation.

**Generation.** Run `python tools/splash_generator.py` to use [splash.json](../art/splash/splash.json). The supplied collection uses 320 × 240 throughout, with eight colors for the robot in `splash_1.png` and four for each other image. Each file may override either the size or the palette count. Command-line `--size` and `--colors` override the corresponding field across the collection. Preserve the aspect ratio and fit the whole image on black. Convert to RGB565 before ranking colors by frequency. The supplied settings skip shades within 48 units of a selected entry in expanded RGB to retain distinct accents. Zero disables that filter. Map each pixel to its nearest palette entry.

**Splash record format.** Each image has an eight-byte prefix. Store the total record size including the prefix as a little-endian `uint32_t`, stored width as a little-endian `uint16_t`, stored height as a `uint8_t` and index depth as a `uint8_t` (2 or 3 bits). Follow this with the little-endian RGB565 palette and a byte per run. Traverse left to right, top to bottom, allowing runs across row boundaries. The linked table supplies the record pointer and actual array size. Validate the prefix against that bound and permit only 320 × 240 or 160 × 120.

| Palette | Palette bytes | Length minus one | Palette index |
| --- | ---: | --- | --- |
| Eight colors | 16 | Bits 7–3 for 1–32 pixels | Bits 2–0 |
| Four colors | 8 | Bits 7–2 for 1–64 pixels | Bits 1–0 |

**Decoding.** `src/screen/splash_decoder.c` verifies the declared size and exact source pixel count before sending any rows. Require 76,800 pixels at 320 × 240 or 19,200 at 160 × 120. Reject truncated, excessive or trailing data. Stream through one 640-byte RGB565 row. For 160 × 120, repeat each pixel horizontally and each completed row vertically to fill the display. A malformed image falls back to black with the version.

With this encoding, a solid screen needs 2,400 run bytes plus 20 header bytes. The worst case needs 76,800 run bytes plus the header. Budget the actual generated records, alignment and collection table against the [application slot](#flash-expansion). PNG file sizes cannot establish the encoded footprint.

## 3. Acquisition, filtering and timekeeping

### Scan definition

A conversion is one ADC reading. A scan, also called a DMA round, is one pass through the active channel table. A history entry pairs two filtered values from one scan. A measurement log window groups raw samples from multiple complete scans.

**D5 — Two acquisition tables.** Keep the 12 MHz ADC clock. Each conversion takes the selected sampling time plus 12.5 ADC cycles. Ranks below are one-based. Pass zero-based indices to the GD32 driver. Bind filter state and calibration to physical channels so a change of rank never changes their meaning.

**Full table** — normal meter operation, power-on default. Continuous scans use 239.5 sampling cycles per input. Each conversion takes 21 µs, so five conversions take 105 µs per round, about 9,524 samples/s per channel. Current follows voltage by 21 µs.

| Rank | Pin / ADC input | Meaning | Proposed low-pass time constant |
| ---: | --- | --- | ---: |
| 1 | PA3 / IN3 | Auxiliary diagnostic input | 20 ms |
| 2 | PA4 / IN4 | Main battery voltage | 10 ms |
| 3 | PA6 / IN6 | Load current | 10 ms |
| 4 | PA7 / IN7 | Unidentified diagnostic input | 20 ms |
| 5 | PB0 / IN8 | Servo potentiometer | 62.5 ms |

**Fast table** — PC STREAM MODE only. Choose the [acquisition method and default rate](fast-data-streaming.md#firmware-builds) at build time. A `start_fast [Hz]` argument overrides the default for this boot. Sequential builds use two ranks on ADC0. Dual builds use PA4 on ADC0 and PA6 on ADC1, one regular rank per ADC, triggered simultaneously. All use `start_fast` and the same wire order.

| Wire order | Pin / ADC input | Meaning | Stream representation |
| ---: | --- | --- | --- |
| 1 | PA4 / IN4 | Main battery voltage | Raw 12-bit ADC code |
| 2 | PA6 / IN6 | Load current | Raw 12-bit ADC code |

Reserve TIMER2 for fast mode. Its 72 MHz clock and prescaler 0 give a scan rate of `72,000,000 / (CAR + 1)` Hz. Select the internal CH0 compare reference (`O0CPRE`) as TRGO and disable ADC continuous conversion. PWM1 with compare at `(CAR + 1) / 2` gives one rising edge per period. Leave the CH0 pin output and timer interrupts disabled. PA6 must remain an analog input. The original update-event trigger produced no ADC conversions on the test board.

The table covers the build defaults. The selectable 10, 20, 25 and 40 kHz rates use CAR values 7,199, 3,599, 2,879 and 1,799 respectively. They use the same acquisition cycles and skew as 50 kHz for each ADC configuration.

| Acquisition | Nominal pairs/s | CAR | Sampling cycles per input | PA4 to PA6 skew | Two conversions | Trigger period |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Sequential | 50,000 | 1,439 | 71.5 | 7 µs | 14 µs | 20 µs |
| Sequential | 100,000 | 719 | 41.5 | 4.5 µs | 9 µs | 10 µs |
| Dual (default) | 50,000 | 1,439 | 71.5 | 0 µs | 7 µs | 20 µs |
| Dual | 100,000 | 719 | 71.5 | 0 µs | 7 µs | 10 µs |
| Dual (experimental) | 200,000 | 359 | 41.5 | 0 µs | 4.5 µs | 5 µs |

Conversion times exclude trigger latency. See the [dual ADC bench test](fast-data-streaming.md#200-khz-bench-test) for throughput and accuracy checks.

### DMA and runtime switching

**Circular DMA.** Enable half-transfer, full-transfer and error interrupts. Read only the completed half while DMA fills the other. The transfer count and offsets below are in 16-bit transfers for single ADC and 32-bit transfers for dual ADC. Each fast half contains 15 consecutive PA4/PA6 pairs in scan order. At 10, 20, 25 and 40 kHz the completion intervals are 1,500, 750, 600 and 375 µs respectively.

| Mode | Scans per half | Transfer count | Half offsets | Completion interval |
| --- | ---: | ---: | --- | ---: |
| Full | 1 | 10 | 0 and 5 | 105 µs |
| Sequential, 50 kHz | 15 | 60 | 0 and 30 | 300 µs |
| Sequential, 100 kHz | 15 | 60 | 0 and 30 | 150 µs |
| Dual, 50 kHz | 15 | 30 | 0 and 15 | 300 µs |
| Dual, 100 kHz | 15 | 30 | 0 and 15 | 150 µs |
| Dual, 200 kHz | 15 | 30 | 0 and 15 | 75 µs |

**One-way transition.** Every application boot begins on the full table. Interactive metering, measurement CSV and ADC diagnostic CSV use that table. Direct calibration temporarily selects both fast rates and restores the full scan before replying. This leaves the USB console in interactive mode. Once `start_fast` is accepted, **only an MCU reboot can restore normal operation**. The mode lives in RAM and is independent of the USB session.

1. Accept the command after normal startup and while calibration capture and flash writes are idle. If a previous ADC failure has disabled PWM, entering fast mode must leave it disabled. Immediately latch fast mode, freeze the commanded pulse width, stop normal stream production and disable command processing. Discard unread command bytes, even if they follow the command terminator in the same USB packet.
2. Finish any in-flight LCD transfer, cancel all ordinary redraws and paint `PC STREAM MODE` once. Finish any started CSV line before sending binary data as specified in section 7. A stalled USB transmitter must not delay the ADC transition.
3. Finish the last full scan, stop ADC requests and DMA and discard any partial scan. Clear stale transfer, error and pending interrupt flags. Load the timer settings with acquisition stopped. Configure the selected converters and arm the 120-byte DMA buffer and ADCs before starting TIMER2. Start at rank one in the first half.
4. Run only raw pair capture, USB transport, necessary timekeeping and fault handling. **Do not run any low-pass filter (LPF)** or other sample processing. Stop CSV statistics, charge integration, history, knob tracking, display refresh and tones. Hardware PWM continues at the held width.
5. On an ADC timeout or DMA error, restart the fast table at the selected rate. Never fall back to five channels, re-enable the CLI, or inject a fault message into the binary stream. A USB bus reset, port close, host disconnect or reconnect cannot change the selected table while the MCU remains powered.

### Filtering and deadlines

For the normal meter, use an independent time constant for each physical input. The **proposed** first-order low-pass filter uses coefficients calculated outside the interrupt for the 105 µs scan period.

`filtered += alpha × (raw − filtered)`, where `alpha = 1 − exp(−scan_period / tau)`.

Use the same time unit for both operands of the ratio. Seed from the first valid sample. Retain fractional ADC counts internally, for example with 16 fractional bits and a signed 64-bit intermediate for the correction. Round only at a defined output boundary. Verify small steps eventually move the filter. The proposed 10 ms and 62.5 ms filters reach about 95% of a step in 30 ms and 187.5 ms respectively. PC STREAM MODE sends both raw codes directly from the completed DMA half. It never initializes, updates or reads the filters for this stream.

| Consumer | Input | Update |
| --- | --- | --- |
| Fast PC stream | Every raw PA4 and PA6 pair | One batch of 15 scans per completed DMA half |
| PC measurement statistics | Every raw PA4 and PA6 code during measurement logging | Each full scan, independent of filtering |
| Charge | Calibrated current from each scan | Each full scan, see section 4 |
| Servo | Filtered PB0 | Update on full scans only, latch on timer rollover |
| Plot history | Filtered PA4 and PA6 from the same scan | One pair every 25 ms in meter mode |
| ADC debug CSV | Latest five filtered ADC codes | Every 100 ms while enabled |
| Text / graphical elements | Coherent filtered values converted to engineering units | Latch numbers every 200 ms, render animation every 100 ms |

Remove the old 21 ms Kalman update, separate current text smoothing and 100 ms sampling of displayed voltage.

**Proposed scheduling.** Use the millisecond tick for wall-clock deadlines and the active scan period for integration. Test elapsed time with unsigned subtraction across tick wrap. Advance history and display deadlines by their period. Use the first completed scan at or after each 25 ms deadline for history. At the nominal meter rate a 25 ms interval contains 238–239 full scans. A fixed scan divisor would introduce drift. Skip obsolete frames and render the latest snapshot. Never synthesize missing measurements by repeating one late sample. Logging uses the actual emission time as specified in section 7.

| Mode | CPU cycles per DMA half at 72 MHz | Proposed average acquisition budget (25%) | Hard limit for latency plus processing |
| --- | ---: | ---: | ---: |
| Full | 7,560 | 1,890 cycles | < 105 µs |
| Fast, 50 kHz | 21,600 | 5,400 cycles | < 300 µs |
| Fast, 100 kHz | 10,800 | 2,700 cycles | < 150 µs |
| Fast, 200 kHz | 5,400 | 1,350 cycles | < 75 µs |

Measure the worst case at coinciding deadlines with USB and LCD active in meter mode and with continuous CDC transfers in fast mode. Detect DMA errors, unexpected half order, pending completions indicating overrun and a stopped scan counter. Count faults and invalidate affected intervals. On failure in meter mode, [shut down PWM](#5-servo-pulse-generation) before attempting to restart acquisition. In fast mode retain the fixed PWM command and recover using the two-channel table. If time is tight, move work such as rendering conversions and snapshot formatting to the foreground. Keep per-scan filtering, statistics and integration in the full-scan completion path. In fast mode keep the interrupt limited to pair capture and buffer management.

### History

Maintain two `uint16_t[328]` circular arrays, one shared next-write index, a valid count and a monotonically advancing pair counter. Store both values before publishing the index. The arrays occupy **1,312 bytes**. They hold 8.200 s of intervals at 40 Hz. The oldest and newest of 328 consecutive points are 8.175 s apart.

**History representation.** Store filtered ADC counts with four fractional bits (unsigned Q12.4, code × 16, range 0–65,520). Convert through the active calibration when rendering. This avoids overflowing a 16-bit mA field above 65.535 A and allows a calibration preview to reproject recent history. Store invalid gaps separately or use `0xFFFF` as the missing-sample marker. Never plot a missing entry as zero.

## 4. Calibration and measurement arithmetic

### Conversion model

Each of voltage and current must support an optional zero and two optional reference points, A and B. A reference is usable only when **both** its ADC value and its physical value are nonzero. A zero calibration is a separate observation at zero physical input. A genuine ADC code of zero can be valid for this observation.

**D2 — Units.** Use integer mV and mA in unsigned 32-bit fields for voltage and current references respectively. **ADC encoding.** Represent each persisted ADC value as unsigned Q12.4, the same format as history. A stored value of 16,000 means 1,000 ADC counts. A presence bit per zero point distinguishes measured zero from absent zero. Debug CSV reports ordinary integer ADC counts.

**D3 — First boot.** Without saved settings, use the first-board voltage references at zero and [24,182 mV for sequential builds](bench-measurements.md#default-calibration) or [24,186 mV for dual ADC builds](bench-measurements.md#dual-adc-calibration). Prefer the meter's factory current points at 0, 5,000 and 10,000 mA. If unavailable or invalid, use the first-board unloaded, 1,000 mA and 5,000 mA points at 24 V. Dual ADC defaults include matching 10 and 100 kHz points for each channel using first-board data. Leave fast current points empty on factory import. The 3 A check is independent. Values above the highest references are extrapolated. Enable current, power, charge and measurement CSV immediately. Use the nominal rules below when a channel has no A or B reference.

**Partial calibration.** Resolve each channel independently. Let `x` be its ADC value and `z` its recorded zero, or zero counts when no zero is present. Use ordinary counts including any fractional part. Reject a zero at the upper rail.

| Usable references | Transfer function |
| --- | --- |
| A and B | Linear from `(z, 0)` to A, then linear from A to B. Continue the A–B slope above B. |
| Only A or only B | Linear from `(z, 0)` through that point. Continue the same slope above it. |
| Neither, voltage | Retain the stock nominal slope of `19,875 / 1,536` mV per ADC count, applied to `max(0, x − z)` in ordinary counts. This gives approximately 52,987 mV at code 4095 with zero offset. |
| Neither, current | Use `160000 × max(0, x − z) / (4095 − z)` mA. This keeps full scale at 160 A when only zero has been captured. With no zero capture, code 819 gives 32 A and 2,048 gives about 80.020 A. |

For a segment with endpoints `(x0, y0)` and `(x1, y1)`, use `y = y0 + (x − x0) × (y1 − y0) / (x1 − x0)`. Clamp below zero to zero. Require positive ADC spans and increasing physical references in A/B order. Treat a partially populated pair as unusable and reject a new inconsistent record. Allow an absent point as an all-zero pair. Reject arithmetic overflow, impossible ADC codes and duplicate endpoints. Precompute slopes outside the ISR and compare fixed-point results against a high-precision reference in tests.

For example, take zero at 100 counts, A at 1,100 counts and 5,000 mA, and B at 1,600 counts and 10,000 mA. At 600, 1,350 and 2,100 counts the results are 2,500, 7,500 and 15,000 mA respectively.

### Power, charge and energy

- Compute live power from calibrated filtered voltage and current. `P_mW = (uint64_t)V_mV × I_mA / 1,000`. At 50 V and 160 A the intermediate is 8,000,000,000. A 32-bit multiply would overflow. Keep full precision for the bar and round separately for text.
- In meter mode charge must accumulate in the DMA completion path. **Proposed** input is the calibrated, unsmoothed current for each completed scan. Accumulate `I_mA × 105` in a 64-bit mA·µs total at the nominal scan rate. Divide by 3,600,000,000 for mAh only when reporting. Use the measured scan interval if the actual ADC timing differs. Do not truncate each increment to mAh.
- For energy, multiply the calibrated, unfiltered voltage and current from each complete scan. Accumulate `V_mV × I_mA × 105` in a 64-bit µW·µs remainder. Carry each 3,600,000,000,000,000 µW·µs into the whole Wh counter. This preserves small contributions and avoids division in the interrupt.
- Start both totals at zero on boot. Stopping and starting either CSV stream leaves them intact. Entering PC STREAM MODE ends metering for that boot. Apply changes to calibration prospectively. A cancel restores coefficients without undoing charge or energy already accumulated under the preview. When acquisition is paused, flag the gap and never backfill missing samples.
- Verify zero-load drift. Clamping each noisy raw sample to zero can bias the integral upward. If significant, decide whether to integrate filtered current or compensate offset before clamping. Record the chosen behavior in the accuracy tests.

## 5. Servo pulse generation

In normal meter operation PA8 must generate a single 50 Hz servo signal with **900–2,100 µs** high time. Retain TIMER0 CH0 in PWM mode, 72 MHz timer input, prescaler 71, reload 19,999, and shadowed compare updates. The counter advances once per microsecond.

**PA8 handoff.** Keep PA8 as an input with a weak pull-down and TIMER0 disabled. The application identifies this behavior to the loader with the CRC-covered ASCII marker `PA8?` at image offset `0x114`. Older loaders wait for PA8 to go low before launching any application. Updated loaders retain that wait only for unmarked images.

Sample the physical pin on each valid full scan. Require 192 consecutive low readings spanning 191 intervals of 105 microseconds (20.055 ms) so a normal servo signal cannot qualify between pulses. Restart the count on any high reading or scan pause. Continue metering, filtering and USB operation while waiting. Report zero pulse width and reject both forms of `pwm`. Once released, start automatically and stop sampling PA8. The timer now drives it.

**Intentional behavior change.** Remove the old 1,100 µs startup guard, arming prompt, knob warning, mandatory endpoint calibration and guard-dependent suspension of metering. Document the consequence next to the enable call. Use a comment like the following.

```c
/* Intentional direct servo output. The first pulse follows the knob,
 * even at full travel. There is no arming step or startup warning. */
```

**D4 — Mapping and response**

1. Seed the strong channel filter from the first complete five-channel scan. When PA8 qualifies, load the initial compare from the latest filtered value so no previous fixed-width pulse precedes it. Start independently of measurement calibration and USB state.
2. Define two adjustable endpoint constants, initially **10% and 90% of ADC full scale**. With 4,095 as full scale, round half up to **410 and 3,686 counts**. Track the minimum and maximum of the filtered position for this boot. Expand the span when a new extreme is observed. Never write learned endpoints to flash.
3. Let `u = clamp((filtered − low) / (high − low), 0, 1)`. Require `high > low`. Give each end a 3% deadband. Define `t = clamp((u − 0.03) / 0.94, 0, 1)` and set `pulse_us = round(2100 − 1200 × t)`. The original direction is **low ADC → long pulse**. With the initial endpoints, codes 410, 2,048 and 3,686 give 2,100, 1,500 and 900 µs respectively.
4. After installation, use a scope with the driven load disconnected to measure first pulse, actual travel, lag and noise. Tune the endpoint constants and filter if needed.

**Manual control.** In interactive mode, `pwm <us>` accepts 900 through 2100 whole microseconds. Freeze endpoint learning and ignore knob movement for pulse generation. Continue sampling and filtering PB0 for diagnostics and handoff. A negative integer restores knob control using the latest filtered position. Both changes use the normal timer rollover. Reject zero, malformed values and out-of-range widths without changing the output. The override survives USB session changes and settings saves, and clears on reboot. Neither command can clear a fault.

**Normal-mode ADC failure — Stop PWM completely.** On a failure before PA8 qualifies, keep it as a pulled-down input to avoid driving against an external high level. During operation, a DMA error, invalid scan sequence or unexpected loss of complete five-channel scans must disable TIMER0 CH0 and its primary output, stop the pulse timer and drive PA8 low. Prevent further compare updates from restarting pulses. No pulse train may remain, even at 900 µs.

- Detect a stalled scan counter from an independent timebase such as SysTick. A stalled DMA interrupt cannot detect its own absence. Check sequence progress even when the raw ADC values are constant.
- Exclude deliberate flash pauses from the stall check. Restart the deadline when acquisition resumes. A failed restart invokes the same shutdown. Fast mode deliberately omits PB0 and follows the separate rule below.

**PWM fault latch.** Use the same shutdown path for a failed PWM start. Set a fault flag before disabling the output. Every enable and compare-update path must respect that flag. **Only an MCU reboot clears it.** ADC recovery, knob movement, settings changes and USB mode changes cannot restart PWM. If startup fails again, keep the output disabled and set the flag again.

Publish the fault independently of ADC snapshots so the display can show it even when scans stop. Check timer configuration when starting PWM. Only ADC progress is monitored periodically. A deliberately held pulse width in fast mode or during a flash save is normal.

**PC STREAM MODE — Hold the last pulse width.** Stop writing the compare register when accepting `start_fast`. For an active output, leave TIMER0 CH0 enabled on PA8 with the same 20 ms period and the last commanded high time. A pending shadow value latches at the next normal rollover. Ignore all subsequent knob movement and freeze the learned endpoints. Even a 2,100 µs command repeats until the MCU resets, including while the host is disconnected if the unit remains powered. The two-channel scan contains no PB0 reading. Entering fast mode while waiting for PA8 keeps PWM off until reboot.

**Reboot.** A new application boot relearns the knob position from the first full scan and uses the initial endpoint seeds. The first pulse after reboot can therefore differ from the pulse held during fast acquisition.

## 6. Display and rendering

**PC STREAM MODE overrides both layouts.** Clear the meter and draw exactly `PC STREAM MODE` once, with no live numbers, graphs, footer, animations or subsequent refreshes during acquisition. Center the white Roboto 16 label on black at X = 160 with baseline Y = 126. Keep this screen through USB interruptions. The next boot follows the ordinary splash and layout sequence. The remaining display rules apply only in meter mode.

### Pixel contract

Coordinates are zero-based and inclusive. The origin is at the top left. X runs from 0 through 319, Y from 0 through 239. Common background is black. Use gray #AAAAAA (RGB565 0xAD55) for solid dividers and white for default text. Draw numeric voltage and its trace in yellow, numeric current and its trace in cyan `#40DFFF`, and power text and fill in magenta. RGB565 values using truncation are `0x0000`, `0xFFFF`, `0xFFE0`, `0x46FF` and `0xF81F` respectively.

```text
            x=0              x=D                              x=319
 y=0..99     voltage text     | voltage history (newest at right)
 y=100       ------------------------------------------------------
 y=101..200  current text     | current history (newest at right)
 y=201       ------------------------------------------------------
 y=202..224  power W    | continuous power bar
 y=225       ------------------------------------------------------
 y=226..239  mAh / Wh              elapsed time        pulse width us
                        ^
                power divider x=120
```

| Element | Required region | Proposed placement |
| --- | --- | --- |
| Two plot bands | Y = 0–99 and 101–200, each 100 px high | Voltage above current. Use the same divider X = D in both. |
| Horizontal rules | Y = 100, 201 and 225 | Gray from X = 0 to 319. |
| Power text | X = 0–119, Y = 202–224 | Center Roboto 16 at X = 60 with baseline Y = 220. Always append `W`. |
| Power divider and fill | X = 120 rule, X = 121–319 fill, Y = 203–223 | Keep rows 202 and 224 black over the fill area. Restore the unused portion to black when the bar shrinks. |
| Bottom bar | Y = 226–239, 14 px high | UNSCII 8 at Y = 229–236. Capacity starts at X = 2, elapsed time centers at X = 160 and the pulse field ends at X = 317. Use white except when PWM is off. |

**Servo status.** While waiting for PA8 or after a fault, clear the entire pulse-width field and show **`PWM OFF` in red** (RGB565 `0xF800`) on black. Reserve X = 262–317 for seven 8-pixel cells. Invalidate this field immediately and repaint it at the next display opportunity, even if no new measurement arrives. Restore the white pulse width on successful startup. A fault keeps the indication red across layout changes and ADC recovery until reboot. Leave all other text colors unchanged. This field appears only on the meter layouts.

### Layout selection and text

**Boot font policy.** The byte at offset `0x00C` in each settings page determines how the application selects the voltage and current font together. Resolve it once at boot. Keep the resulting small or large layout in RAM. Never replace the stored policy with the result of a boot choice.

| Stored byte | Policy | Boot behavior |
| ---: | --- | --- |
| `0` | Random | Randomly choose small or large on each boot. Consecutive boots may select the same size. |
| `1` | Knob | Choose small or large from the PB0 knob ADC reading at boot. Later knob movement has no effect on the layout. |
| `2` | Always small | Use the small font regardless of knob position or random draw. |
| `3` | Always large | Use the large font regardless of knob position or random draw. |

**Selection rules.** For random mode use a separate, equally weighted draw from the seeded global generator after splash selection. For knob mode use raw PB0 from the latest valid full scan at the end of the 2,000 ms splash. This gives the knob voltage time to settle. Codes 0–2,047 select small and 2,048–4,095 select large. Ignore learned endpoints and servo filtering for this decision. Latch the choice before drawing the first meter frame. The delay applies only to font selection. The servo starts independently as soon as PA8 qualifies.

**Meter layouts.** Switching layouts redraws the complete screen, retains history and scale, and repositions the latest numeric snapshot. Coordinates for the two readings below are relative to the top of each 100-pixel band.

| Active layout | Digits | Unit | Divider D | Plot X range | Plot width |
| --- | --- | --- | ---: | --- | ---: |
| Small | Roboto 16, right aligned, baseline Y = 56 | Inline | 56 | 57–319 | 263 px |
| Large | Native Roboto 64, centered at X = 100, baseline Y = 73 | Roboto 16, upper right, baseline Y = 18 | 200 | 201–319 | 119 px |

The default build uses the [four-bit glyph subsets](../src/data/readme.md#meter-fonts) with rounded RGB565 coverage on black. With `WM_COMPACT_FONTS=1`, store only one-bit Roboto 16 and enlarge it 4× for the large readings. Use baseline Y = 74 for those readings to keep the same rows 26–73. All other Roboto text stays at 1×. Both builds support both layouts.

Leave four pixels of padding on each side of the small field and seven around the large text. Account for the extra pixel on the right of `A`. Only redraw detached units when they change. Preserve the dividers and plot regions on text updates.

**Reading precision.** Show one decimal for voltage. Round current to tenths first. Use one decimal through `99.9A`, then round the original mA value to whole amps. For example, 99,949 mA displays as `99.9A`, 99,950 mA as `100A` and 100,500 mA as `101A`. Missing samples show `--.-` with the unit and `--W` for power. For extreme calibration gains, keep the number visible by using metric prefixes and putting the unit below an oversized small reading. These rules apply only to the display. CSV precision is unchanged.

**Other fields.** Use tenths through `99.9W`, whole watts from `100W` through `9999W` and `OVRW` above that range. Round before choosing the format. In both layouts show whole `mAh` for the first two seconds of the meter view, then `Wh` for two seconds and repeat. Show completed hundredths of a Wh while they fit in 13 characters, then whole Wh. Keep `HH:MM:SS` since boot and the commanded pulse in microseconds (for example `1500us`) visible throughout. Clear unused pixels on shorter replacements.

**D7 — Power bar.** For nonnegative power in watts, the requested width in pixels is `200 × sqrt(P / 8000)`. There are **199** drawable pixels to the right of the divider. Use `w = min(199, floor(sqrt(P_mW / 200)))`, implementable with integer square root. Draw no pixels at zero and otherwise fill X = 121 through `120 + w`. At 500, 2,000 and 8,000 W, widths are 50, 100 and 199. This reaches the physical limit at 7,920.2 W. Keep X = 120 gray at every power level.

### Time and amplitude mapping

**D6 — One sample per X pixel.** At every 100 ms animation step four new history entries normally arrive, shifting the plot four columns to the left. Display the newest `W` entries for a plot of width `W`. Use the same sample index for both traces. Never group, resample or stretch values to match a fixed time span.

| Layout | Visible entries per trace | Time represented at 25 ms per pixel | First to last sample |
| --- | ---: | ---: | ---: |
| Small | 263 | 6.575 s | 6.550 s |
| Large | 119 | 2.975 s | 2.950 s |

- Given the next write index `next`, draw sample `(next + 327 − k) % 328` at `X = 319 − k` for `0 ≤ k < min(valid_count, W)`. This puts the newest pair at X = 319. Leave any unfilled columns blank on the left. On layout changes crop or reveal older entries from the same ring.
- Leave the first five rows of each plot black, including above the guides. Draw fixed vertical guides behind both traces every 40 columns, about one second apart. Count left from X = 319 so both layouts share guides at X = 279 and 239. The wider plot also shows X = 199, 159, 119 and 79. Use grey `#222222` (RGB565 `0x2104`) on alternating rows starting at relative row 5. Draw the trace over the dots in the same row buffer.
- Connect consecutive valid Y values with a line or vertical span for continuity. Each column has exactly one measured point per trace. Break the line at gaps. An impulse between 25 ms captures may appear only in the raw USB extrema.
- Start at 10 A and 10 V. Independently advance to the smallest adequate range whenever a recorded filtered value exceeds the current limit. Current must use 10, 20, 40, 80, 160 A. Voltage must use 10, 25, 50 V. Track peaks at insertion so an intervening peak survives a skipped redraw. Never decrease the range during the session. Omit scale labels. Clip excess values to the top edge at 50 V or 160 A. Keep actual numeric readings visible even when a trace is clipped.
- Map a physical value to `Y = band_bottom − round(94 × clamp(value / limit, 0, 1))`. The drawable rows are Y = 5–99 for voltage and Y = 106–200 for current. Reproject all visible points after a range or calibration change. Keep each frame's settings and range fixed throughout rendering.

### Rendering schedule and bandwidth

Latch **all numeric text** together at most once per 200 ms, even when repainting sooner. Update plots and power bar every 100 ms. Use an immutable snapshot per frame. The bar may move between changes of the wattage text. Drawing must never hold a lock across a 25 ms history interval.

**Proposed.** Capture the history cursor, count, total writes and calibration revision briefly. Build per-column Y spans outside the critical section. A full view has `328 − W` spare slots, 65 for small text and 209 for large. If more than that many writes occur during preparation, or the history is reset, discard the result and retry from the latest view.

Stream RGB565 rows with two 320-word buffers, reserving the LCD bus until the final word shifts out. While DMA sends one row, prepare the other. Set the address window once per rectangle. Handle receive-side data or use a verified transmit-only SPI mode. A DMA completion frees the source buffer but does not guarantee the final SPI bit has left the pin. Release chip select only after the peripheral is idle. Validate continuous chip select on the panel.

At 18 MHz the minimum wire time is `pixel_count × 16 / 18,000,000` seconds. Partial plot updates skip the black margins and send 95 rows per plot. Both small-layout plots take **44.42 ms** together, both large-layout plots **20.10 ms**, a full screen **68.27 ms**. These exclude command overhead and CPU work. Repaint only changed rectangles, especially text. If still busy at the next animation deadline, coalesce to the newest frame and count the miss. Never queue an unbounded sequence of redraws.

## 7. USB console, logging and calibration

Use the existing USB CDC ACM virtual COM port and Embedded CLI. The current development identity is `28E9:018A`. Use a USB data cable and 115200, 8N1, local echo off. The CDC line setting is nominal. The data path goes directly through USB bulk endpoints and has no physical UART baud limit. Accept CR, LF and CRLF as one command terminator. Retain `version`, `help` and `reboot` in interactive mode. The latter uses `NVIC_SystemReset()` and the usual bootloader entry checks. None of these commands is available after fast mode is selected.

### Console and stream states

**D9 — One active stream.** Start in interactive mode with normal metering. From interactive mode or either CSV stream the latest valid start selects the output. A start can replace a CSV stream without a preceding stop. **PC STREAM MODE is terminal for this boot.** The following inputs apply only before entry.

| Input | State transition and result |
| --- | --- |
| `bootloader` | Interactive only, no arguments. Request HID entry for one software reset, bypassing PA8, PB0 and PA4. Keep the 10-second HID enumeration timeout for a valid image. |
| `pwm <us>` | Interactive only. Set the servo width in microseconds or use a negative value to resume knob control. |
| `start_log` or `start_log 25`, `start_log 50`, `start_log 100` | Select measurement CSV and start a fresh window. Default 100 ms. Reject other periods. |
| `end_log` | Stop measurement CSV and discard its unfinished window. |
| `start_adc` | Select filtered ADC diagnostic CSV, fixed 100 ms period. |
| `end_adc` | Stop ADC diagnostic CSV. |
| `start_fast [Hz]` | Accept `10000`, `20000`, `25000`, `40000`, `50000` or `100000`, or use the build default when omitted. Enter PC STREAM MODE until MCU reboot. Hold the last servo pulse width and stream unfiltered PA4 and PA6 codes. Disable the command parser immediately. |
| `layout` | Proposed query. Show the active size, pending policy and saved policy separately. |
| `layout random` or `layout knob` | Stage policy 0 or 1 for the next boot. Leave the current size unchanged. |
| `layout small` or `layout large` | Stage policy 2 or 3 and preview the selected size immediately. |
| `layout_save` | Save the staged policy with the last committed calibration. Preserve random or knob mode even when the active size is small or large. |

**CSV and interactive operation**

- During CSV output recognize complete stream start commands and the matching stop without echo. Ignore unrelated lines, nonmatching stops and malformed starts. In interactive mode return `ERR` plus a short reason for invalid arguments. Match whole commands.
- Discard any unfinished measurement window on replacement. Finish a started CSV line through CRLF before transmitting a different format. A repeated CSV start begins a fresh interval with the requested period. For example, `start_log 25` → `start_adc` → `end_log` leaves only ADC CSV active.
- Send an `OK` line ending in CRLF before the first payload. Send no prompts, headers, help or echo within the payload. The first CSV row follows a full interval. Use ASCII decimal, a period as decimal separator, commas without spaces and CRLF endings. A matching CSV stop returns `OK` and the interactive prompt.
- CSV transmission may stall. Keep metering independent. On USB bus reset, reconfiguration or detected port close in ordinary meter mode discard partial input and output and restore the interactive console. Clients may omit DTR.

### PC STREAM MODE

**No stop function exists.** After `start_fast`, the device ignores all host application data, including further stream selections and the CLI `reboot` command. Return to normal operation by resetting the MCU or cycling power to the unit. Closing the terminal or resetting the USB bus cannot do this. If the battery still powers the meter, unplugging USB leaves the fast mode and servo command in effect.

**Command isolation.** Stop feeding Embedded CLI as soon as the start command is accepted. Check the mode before dispatching another byte or starting a new console session. The existing `delay_ms()` in `src/sys_utils.c` calls `cli_process()`. Remove this dependency or bypass that helper throughout fast-mode entry, acquisition and fault recovery. No delay or USB event may reactivate command handling.

**USB handling.** Discard bulk OUT data without inspecting it. Continue servicing USB control requests, endpoint housekeeping and bulk IN completions so the device can enumerate and transmit. Consume the `usb_cdc_new_session()` indication independently of `cli_process()` so writes can resume after reconfiguration. On reconnect, discard stale buffered data and any DMA batch spanning the session boundary. Resume with the first complete fresh batch. Do not send a new greeting, prompt or acknowledgement on reconnect.

**Acquisition.** Display `PC STREAM MODE` once. Acquire one raw voltage/current pair per TIMER2 trigger at the [configured rate](#scan-definition). Preserve scan order. No LPF, calibration, averaging or decimation is applied. Neither the 25 ms history timer nor a CSV deadline gates this stream.

**Binary payload.** Each ADC value is 12 bits. Send two bytes per value and four bytes per scan. Each byte contains **two identification bits and six data bits**. Every byte in the acquisition payload identifies its channel and which half of the sample it carries. There are no timestamps, delimiters, packet headers, calibration, averaging or text in this payload. Use a binary serial reader with newline translation and software flow control disabled. All 256 byte values can occur.

**Bit allocation.** Use bits 7–6 for the tag and bits 5–0 for the data. Send voltage first, low six bits first within each channel. Let `V` and `I` be the unsigned, unfiltered 12-bit PA4 and PA6 codes from the same scan.

| Byte in pair | Tag (bits 7–6) | Payload (bits 5–0) | Byte range |
| ---: | --- | --- | --- |
| 0 | `00` | Voltage bits 5–0 | `0x00–0x3F` |
| 1 | `01` | Voltage bits 11–6 | `0x40–0x7F` |
| 2 | `10` | Current bits 5–0 | `0x80–0xBF` |
| 3 | `11` | Current bits 11–6 | `0xC0–0xFF` |

```c
/* Encode one completed PA4, PA6 scan. */
b[0] = (uint8_t)(V & 0x3F);
b[1] = (uint8_t)(0x40 | ((V >> 6) & 0x3F));
b[2] = (uint8_t)(0x80 | (I & 0x3F));
b[3] = (uint8_t)(0xC0 | ((I >> 6) & 0x3F));

/* Decode only after checking all four tags in order. */
V = (b[0] & 0x3F) | ((b[1] & 0x3F) << 6);
I = (b[2] & 0x3F) | ((b[3] & 0x3F) << 6);
```

| Voltage code | Current code | Wire bytes in hex |
| --- | --- | --- |
| `0x000` | `0x000` | `00 40 80 C0` |
| `0xABC` | `0x123` | `3C 6A A3 C4` |
| `0xFFF` | `0xFFF` | `3F 7F BF FF` |

**PC decoder.** Preserve partial pairs across reads. Accept only tag order `00 → 01 → 10 → 11`, then publish one pair. On a mismatch discard the partial pair and wait for tag `00`, reusing the mismatching byte immediately if it already carries `00`. These tags allow alignment recovery. They cannot detect a change confined to the data bits or the loss of a whole four-byte pair. Save the initial JSON header with each capture. For a continuous segment, derive the pair period from `rate_hz` and the current offset from `current_delay_ns` (zero for dual ADC). The emission-time rule in D8 applies to measurement CSV.

**Continuous output.** Send one `OK` line ending in CRLF, then one [JSON header](fast-data-streaming.md#stream-header) ending in LF on initial entry. Send only tagged sample bytes after that LF. There is no trailer, text status, drop-count report or end marker. A PC ending its own capture should discard any incomplete final pair. Starting a reader partway through an existing stream requires only tag alignment.

**Fast stream transport.** Buffer 480 complete pairs in a single-producer, single-consumer ring. Each binary CDC write carries exactly 15 pairs (60 bytes), avoiding the extra zero-length transfer the current driver appends at exactly 64 bytes. Host reads can split or combine batches. See the [PC receiver guide](fast-data-streaming.md) for session handling and decoding.

| Rate | Payload bytes/s | Time per batch | Average CDC writes/s | Empty ring capacity in time |
| --- | ---: | ---: | ---: | ---: |
| 10 kHz | 40,000 | 1,500 µs | 666⅔ | 48 ms |
| 20 kHz | 80,000 | 750 µs | 1,333⅓ | 24 ms |
| 25 kHz | 100,000 | 600 µs | 1,666⅔ | 19.2 ms |
| 40 kHz | 160,000 | 375 µs | 2,666⅔ | 12 ms |
| 50 kHz | 200,000 | 300 µs | 3,333⅓ | 9.6 ms |
| 100 kHz | 400,000 | 150 µs | 6,666⅔ | 4.8 ms |
| 200 kHz | 800,000 | 75 µs | 13,333⅓ | 2.4 ms |

If the ring fills, discard incoming batches whole and keep sampling. Never overwrite data being transmitted. Count firmware drops internally for instrumentation. This counter is unavailable through the disabled console. Use long timed captures to measure delivered pairs per second.

### Measurement CSV

| Column | Name | Source and format |
| ---: | --- | --- |
| 1 | `millis` | Actual emission tick in unsigned decimal milliseconds since application startup, modulo 2³² |
| 2 | `avg_V` | Voltage converted from the window mean ADC code, V, two decimals |
| 3 | `avg_A` | Current converted from the window mean ADC code, A, two decimals |
| 4 | `min_V` | Voltage at minimum raw voltage code, V, two decimals |
| 5 | `max_V` | Voltage at maximum raw voltage code, V, two decimals |
| 6 | `min_A` | Current at minimum raw current code, A, two decimals |
| 7 | `max_A` | Current at maximum raw current code, A, two decimals |
| 8 | `charge_mAh` | Cumulative charge at the same boundary, rounded to three decimals |
| 9 | `energy_Wh` | Cumulative energy at the same boundary, rounded to three decimals |
| 10 | `pwm_us` | Commanded servo pulse width at window close in whole microseconds, 0 when disabled |

Example row

```csv
12300,24.08,5.03,24.00,24.15,4.91,5.18,17.125,0.412,1500
```

Maintain the following independent state **for each** of PA4 voltage and PA6 current. Update from the unfiltered 12-bit code for every completed scan. Keep both channels in the same window.

| Field | C type | Initial / reset value | Per-scan update |
| --- | --- | ---: | --- |
| minimum | `int16_t` | −1 | Replace if unset or sample is lower |
| maximum | `int16_t` | −1 | Replace if unset or sample is higher |
| sum | `uint32_t` | 0 | Add raw ADC code |
| count | `uint32_t` | 0 | Increment once |

**D8 — CSV stalls are acceptable.** Emission defines the window. Average the raw samples first and then apply calibration once to each mean. Preserve fractional counts through the division. Convert the raw minima and maxima separately. With the two-slope current example in section 4, equal numbers of codes 600 and 1,600 average to 1,100. Report **5.00 A**. Averaging the calibrated samples would give 6.25 A. Charge uses individually converted samples and can therefore differ from the integral of the reported means.

Use the device's `millis()` when it begins emitting the row. Take the timestamp and close both channels together. The next window starts at exactly this boundary. A nominal deadline only makes the row eligible for emission. USB delivery to the PC can occur later.

**Proposed implementation**

1. Start fresh statistics when measurement logging starts. At the selected interval, check that the previous line has cleared and the CDC transmitter can accept a new line. Keep servicing input while waiting.
2. At the start of the emit operation, briefly exclude the DMA writer, read the millisecond tick, swap the active statistics with a reset pair, and snapshot the corresponding charge, energy, servo pulse width and calibration revision. Restore interrupts immediately. Each scan processed before the swap belongs to the closing window and each one processed afterward to the new window, even within the same tick.
3. Format the captured values in the foreground and submit the first packet immediately. Keep the byte offset for any remainder. Never wait for the host in a critical section or queue a backlog of previously closed windows. Schedule the next emission relative to this actual tick using unsigned elapsed time.
4. If a 100 ms window starts at 12,200 ms and CDC becomes writable at 12,307 ms, print `12307` and include all scans accumulated over those 107 ms. The next row is due at 12,407 ms. Do not fabricate rows for missed periods. Use timestamp gaps on the host to detect late or missing rows.

A nominal 100 ms window contains 952–953 full scans. Even 1,000 full-scale codes total only 4,095,000. Guard both sum and count against overflow during an extended stall. Mark an overflowing or faulted window invalid, skip its output and start clean. Never convert empty statistics. Charge continues independently. Use integer decimal formatting to limit flash use.

### ADC diagnostic CSV

Target 100 ms between reports. A stall delays the next report. When writable, send the actual emission tick and the latest **filtered** ADC codes in full-table rank order. Skip obsolete snapshots. Round and clamp to 0–4,095. Print each as an unsigned base-10 16-bit value. No engineering conversion, window extrema or charge fields appear here.

```text
millis,PA3_IN3,PA4_IN4,PA6_IN6,PA7_IN7,PB0_IN8
12300,3400,1861,1102,16,2000
```

The first line above explains the fields. Only the second line is a wire example.

**CSV transport.** Both CSV formats tolerate a stalled host and variable intervals. A line can span several 64-byte USB transfers. Finish every started line, including its CRLF, before sending the next record or changing format. Test more than 200 ms of host backpressure at 25 ms and require the graph, charge and servo to continue in normal operation. The current CLI waits for pending output before reading new input. Keep CSV command reception separate from the transmit path. Disable reception by the command parser entirely upon accepting `start_fast`.

### Calibration commands

Operate on a RAM working copy with a separate last-committed copy. Commands run in interactive mode. Use positive decimal integers without suffixes for reference values. For example, `calib_curr_a 5000` captures 5 A and `calib_volt_a 12000` captures 12 V.

| Command | Argument | Action |
| --- | --- | --- |
| `calib_volt_zero` | None | Capture PA4 at zero applied voltage. |
| `calib_volt_zero_shift` | None | Capture PA4 at zero voltage and translate existing voltage references. |
| `calib_volt_a` | mV | Capture PA4 at reference A. |
| `calib_volt_b` | mV | Capture PA4 at reference B. |
| `calib_curr_zero` | None | Capture PA6 at zero current. |
| `calib_curr_zero_shift` | None | Capture PA6 at zero current and translate existing current references. |
| `calib_curr_a` | mA | Capture PA6 at reference A. |
| `calib_curr_b` | mA | Capture PA6 at reference B. |
| `slow_sample` | None | Average PA4 and PA6 over one second without changing calibration. |
| `calib_volt_a_set`, `calib_volt_b_set` | mV, ADC counts | Set the voltage reference from a previous measurement. |
| `calib_curr_a_set`, `calib_curr_b_set` | mA, ADC counts | Set the current reference from a previous measurement. |
| `calib_clear` | `volt` or `curr`, followed by `zero`, `a` or `b` | Clear one point in the RAM working copy and immediately preview the resulting curve. |
| `calib_view` | None | Show active zeros and pairs, ADC units, physical references, nominal or measured source per channel, unsaved changes and storage health. |
| `calib_save` | None | Validate and mirror the working calibration, preserving the last committed font policy. Report success only after verification. |
| `calib_cancel` | None | Restore the most recent committed calibration or the boot defaults when no record exists. Leave the layout preview alone. |
| `calib_destroy` | None | Erase and verify both application settings pages, including the layout preference. Reapply the fallback order on reboot. Leave page 13 intact. |

**Deferred calibration.** `slow_sample` uses 9,524 consecutive full scans (1,000,020 µs nominal) for both channels. Freeze the raw sums and extrema at that boundary even if the console stalls. Report ADC means rounded to 1/16 count, calibrated mV and mA from the unrounded raw means, and raw minimum and maximum. Flag each channel that reaches 4,095 as clipped. Abort on a scan failure or USB session loss. The command leaves the working points and curve revision unchanged.

The four `_set` commands accept the positive integer reference followed by the absolute ADC count with up to four decimal places. Round once to the nearest 1/16 count and reject codes at either rail. Apply the same ordering and curve validation as a capture. No new sample or flash write occurs. Manual edits and zero shifts leave the fast points and their reference values untouched.

**Zero shift.** Use only the 953 normal scans. In signed sixteenths of a count, add the new zero minus the working zero (zero counts if absent) to the ADC coordinate of each populated reference on that channel. Keep physical values and missing references unchanged. Reject the whole change if either coordinate would leave the ADC range or the curve fails validation. With no references, use the normal zero-only rules, including the fixed 160 A full-scale endpoint for current. Report the resulting channel and leave persistence to `calib_save`.

**Direct capture procedure**

Ordinary voltage and current zero, A and B use the same transaction. Pause servo pulses at the next frame boundary and ignore 32 normal scans to let an active pulse finish. Take 953 fresh normal scans. At a DMA boundary stop the meter, select the streaming ADC arrangement at 10 kHz, then repeat at 100 kHz. At each rate discard the first 10 ms and average exactly 100 ms (1,000 and 10,000 pairs). Ignore unused pairs in the final DMA half. Do not enqueue calibration data for USB. The display can pause and charge integration skips the gap.

On completion or interruption, restore the five-rank table before resuming pulses. Set the first resumed compare from the latest filtered knob position or the active manual override. A real ADC fault leaves PWM disabled as usual. Capture the same physical value for both fast endpoints independently of the editable meter reference. Only one ADC arrangement is stored. The first successful capture with a different arrangement starts a fresh pair of fast curves in the working copy.

1. The operator establishes a stable known input and submits the command. Keep the reference fixed for all three acquisitions. Reject changes, saves and stream starts while capture is pending. Abort on scan failure or USB session loss.
2. Compute `round(16 × sum / count)` in wide arithmetic. Reject missing or faulty scans, saturation at the upper rail, invalid units, overflow and inconsistent points. Code zero is allowed for a zero capture. Report all three means and the normal scan minimum and maximum so the operator can assess stability. Establish an acceptable noise span from bench measurements before adding an automatic rejection threshold.
3. Apply the candidate coefficients together at the next scan boundary, then report the accepted values. On failure retain the previous working copy. Let the operator check the screen or start and stop a log before saving. The calibration path must write only through the settings backend.

**Clearing an individual point.** For example, `calib_clear curr b` removes current reference B from all three sets, leaving zero and A intact. Clear both the ADC and physical fields of an A or B reference. Clearing a zero removes its presence flag and stored code. Recompute the curve using section 4, including the zero-only rule when the last reference is cleared. Reject invalid arguments without changing the working copy. `calib_cancel` undoes pending edits and `calib_save` persists them. Clearing a point requires neither an ADC capture nor a flash erase.

After successful destruction, invalidate the committed RAM copy, keep the current measurement coefficients only until reboot, and reject subsequent save attempts until reboot. Report the partial outcome if either erase fails. A surviving valid page will restore its peer on reboot. A reset during destruction may therefore preserve the old settings.

## 8. Non-volatile storage and recovery

### Memory ownership

This table describes the current build. All ranges are half-open. Addresses are byte addresses, page numbers are zero-based and each page is 1,024 bytes. The application may grow as described under [flash expansion](#flash-expansion).

| Start | End exclusive | Pages | Owner |
| --- | --- | --- | --- |
| `0x08000000` | `0x08003400` | 0–12 | HID bootloader |
| `0x08003400` | `0x08003800` | 13 | Read-only factory current calibration fallback |
| `0x08003800` | `0x08009000` | 14–35 | Available for a relocated application |
| `0x08009000` | `0x0801F800` | 36–125 | Application image including its header and splash collection |
| `0x0801F800` | `0x0801FC00` | 126 | Main configuration |
| `0x0801FC00` | `0x08020000` | 127 | Backup configuration |

**D1 — First installation and ownership.** Assume the chip erase needed for SWD access removes every existing flash page. The installation must supply the HID v4 loader at `0x08000000` and a stamped application at the agreed base, currently `0x08009000`. A blank chip has no HID updater. Subsequent HID updates replace only the application. Keep the settings pair outside the update range.

Pages 126 and 127 belong exclusively to the new application settings. There is no dependency on archiving, recognizing or migrating the old 20-byte operating configuration. Loading stock firmware is outside the supported lifecycle. A future stock restoration would have to recreate both pages.

### Flash expansion

**Policy.** If the application and its artwork outgrow the current slot, claim more internal flash. The old factory calibration location may become part of the application. Keep the loader and both settings pages outside the image. The runtime settings driver may erase or program only pages 126 and 127 in every layout.

**Current layout.** The [current application](new-firmware-impl/04-streaming-and-release.md#release-record) with native meter fonts and five mixed-palette splashes exceeds 57 KiB. The 90 KiB slot reaches the start of settings and preserves the vector address. If more space is needed, remove the legacy calibration workflow and move the base down to the first page after the loader. These are alternative build configurations, never overlapping allocations within one image.

| Application layout | Start inclusive | End exclusive | Pages | Capacity |
| --- | --- | --- | --- | ---: |
| Earlier build | `0x08009000` | `0x08017400` | 36–92 | 57 KiB |
| Current | `0x08009000` | `0x0801F800` | 36–125 | 90 KiB |
| Reclaim all space after the 13 KiB loader | `0x08003400` | `0x0801F800` | 13–125 | 113 KiB |

The first expansion adds 33 KiB. Relocating adds another 23 KiB, including page 13. Once reclaimed, `0x08003400` contains the application vector table. Never interpret it as calibration or write it from settings code. Include artwork in the stamped image length and CRC.

**Before changing a limit**, update and test the application, bootloader and PC tools as a set.

- Update `linker/wm150_app.ld` origins, lengths and assertions, `inc/wm_hardware.h`, loader `APP_BASE` and `APP_END` in `bootloader/Inc/config.h`, and address checks in `bootloader/Src/flash.c`. Preserve the loader's 13 KiB bound, application vector alignment, header offset `0x104` and correct vector relocation at handoff.
- Update `bootloader/py_tool/fw_update.py`, its validation shared with `stamp_image.py`, size reporting, loader notes and tests that assume a fixed page count. Test exact-limit images, one byte over, reset vectors, CRC and a last-page write that stops before page 126.
- Select the layout before first installation if possible. The currently built loader enforces its compiled range. An expanded build requires a matching loader installed separately. The application-only HID update cannot replace the loader.

### Version 2 page layout

Both pages must be byte-for-byte mirrors after a successful save. Encode little-endian fields explicitly. Use `0xFF` for all reserved bytes. The generation counter resolves interrupted saves where both pages are valid but different. It changes independently of the schema version.

| Offset | Size | Encoding and meaning |
| --- | ---: | --- |
| `0x000` | 4 | `uint32_t` magic `0x35314D57`, ASCII `WM15` in byte order |
| `0x004` | 4 | `uint32_t` configuration version, 2 for new writes |
| `0x008` | 4 | `uint32_t` generation, initially 1, incremented on each changed save |
| `0x00C` | 1 | `uint8_t` [boot font policy](#layout-selection-and-text), 0 random, 1 knob, 2 always small, 3 always large |
| `0x00D` | 1 | Zero flags for meter current and voltage in bits 0 and 1, fast current and voltage in bits 2 and 3. Bit 4 indicates dual ADC fast samples. Bits 5-7 are zero. |
| `0x00E` | 2 | Reserved |
| `0x010` | 2 | Current zero, `uint16_t` Q12.4 ADC value |
| `0x012` | 2 | Reserved |
| `0x014` | 2 | Voltage zero, `uint16_t` Q12.4 ADC value |
| `0x016` | 2 | Reserved |
| `0x018` | 8 | Current A |
| `0x020` | 8 | Current B |
| `0x028` | 8 | Voltage A |
| `0x030` | 8 | Voltage B |
| `0x038` | 20 | Fast current |
| `0x04C` | 20 | Fast voltage |
| `0x060` | 924 | Reserved through `0x3FB` |
| `0x3FC` | 4 | `uint32_t` CRC-32 over the preceding 1,020 bytes |

Each fast channel stores a pair of Q12.4 zero codes at +0, the A reference in mA or mV at +4 and its codes at +8, then the B reference at +12 and its codes at +16. Code pairs are two unsigned 16-bit integers in 10 kHz, 100 kHz order. Physical references are unsigned 32-bit integers. A missing fast reference has a zero value and two zero codes. Clear bit 4 if neither fast channel contains a point.

Version 1 has only bits 0 and 1 in the flags byte and reserves the range from `0x038` through `0x3FB`. Read those pages with empty fast points. Mirror repair preserves the original bytes. The next explicit save writes version 2, which older firmware treats as an unsupported newer schema.

Each eight-byte point contains `uint32_t` mA or mV at +0, `uint16_t` Q12.4 ADC value at +4 and two reserved bytes at +6. Encode absent data fields as zero. Preserve reserved bytes as specified. Assert byte offsets and lengths in tests. Do not serialize compiler padding.

Use CRC-32/ISO-HDLC with reflected polynomial `0xEDB88320`, initial and final XOR `0xFFFFFFFF`, in ascending address order. The check value for ASCII `123456789` is `0xCBF43926`. This matches `zlib.crc32`. Exclude the CRC field entirely. The image stamper's zero-substitution rule is specific to firmware images. The existing hardware CRC technique can process all 255 data words after peripheral reset with the appropriate bit reversal and final complement.

### Boot selection and write order

Validate magic, supported format, CRC, font policy (only 0–3 are valid), flags, presence and calibration constraints before using a page. Compare generations modulo 2³². A positive unsigned difference less than 2³¹ means newer. Treat a half-range difference as ambiguous.

**Version handling.** Before applying the repair table, check for a newer schema with intact magic and CRC. In that case preserve both pages, inhibit automatic repair and saves, and report the incompatibility until the operator explicitly resets settings. Run with a supported copy if available, otherwise use the fallback order below. In the table, invalid means erased or damaged.

| Main | Backup | Boot action |
| --- | --- | --- |
| Valid | Identical valid | Load main. Perform no flash write. |
| Valid | Invalid | Load main and repair backup from the exact validated image. |
| Invalid | Valid | Load backup and repair main from the exact validated image. |
| Valid | Valid, different generations | Load the newer page and repair the older one. |
| Valid | Valid, same generation but different payload, or ambiguous ordering | Proposed tie break is main for this boot. Report the conflict and retain both for inspection. |
| Invalid | Invalid | Use the blank-device procedure below. This is the expected first boot. |

**Save.** Construct one complete new generation. Skip unchanged saves when both copies match. Erase the backup first, program data, program its CRC last, and verify by readback and full validation. Only then erase, program and verify main with the identical image. Use page erase and aligned programming, relock flash on every exit, and enforce the two allowed addresses in the driver. If backup is the only valid or newest copy, repair main before starting the next save. If that repair fails, cancel the save. A repair copies the same generation and touches only the target.

**Interruption.** During an update of an existing mirrored pair, the old main remains the recovery source until the new backup is valid. Once the new backup is valid it can win at boot even if the PC never saw a success response. If the second write fails, reload the newest valid copy into the committed state and report a degraded mirror. A failed repair must leave the source intact. Avoid repeated automatic retries on every loop.

**D10 — Short flash gaps are acceptable.** Schedule saves and erases only when streaming and calibration capture are idle. Finish any in-flight LCD transaction and pause acquisition at a scan boundary. **Proposed** behavior is to leave the hardware PWM repeating its last compare during this short pause. Flash-resident interrupts may stall. Measure the gap with a free-running timer, reconcile the millisecond clock, restart with a complete scan and acknowledge the operation. Exclude the gap from charge, mark missed history deadlines as invalid and resume without synthesizing measurements. Test both successful and failed writes.

### Blank-device behavior

1. Use the selected application record in full, including any points the user cleared. Skip page 13 when a valid mirror exists.
2. Otherwise use font policy `2` (small) and the first-board voltage calibration. Check the 60-byte factory record at `0x08003400` for current calibration. The voltage sample captured under load has no known reference voltage. Ignore it and the old knob endpoints.
3. If the factory record is missing or invalid, use the first-board current calibration too. A full chip erase always takes this path.

**Factory format.** Require completion stage `0x55` at offset `0x38` and the four board-specific halfwords at `0x30` through `0x36` checked by the original startup routine at `0x0800D4E4`. Read the little-endian 32-bit sums at offsets `0x00`, `0x04` and `0x0C` for 0, 5 and 10 A. Check the ADC range, increasing order, original load acceptance windows and redundant upper span and intercept at `0x1C` and `0x24`. Convert each 64-sample sum to Q12.4 using integer division `(sum + 2) / 4`. Validate both curves before using the result.

**Persistence.** Keep the fallback in RAM at generation zero. The first explicit calibration or layout save creates generation 1 on backup then main. Never write page 13. Repeat selection after `calib_destroy` and reboot. Report mirror health separately from `current_source=saved`, `factory` or `defaults` in `calib_view`. This source describes the baseline before unsaved edits.

## 9. Implementation sequence and verification

### Resource limits

The reference application build with Arm GCC 10.3.1 and all five default splashes uses **57,980 of 92,160 flash bytes**, leaving **34,180 bytes**. Static RAM is 732 bytes of initialized data plus 5,060 bytes of zero-initialized data. With 20,480 bytes of SRAM and the linker's 2,048-byte stack reserve, 12,640 bytes remain before additional allocations. These are baseline measurements. Measure again after each change and after linking each generated splash collection. Apply the [expansion policy](#flash-expansion) if the stamped image no longer fits.

| Proposed working storage | Bytes | Calculation |
| --- | ---: | --- |
| ADC double buffer | 120 | 2 halves × 15 pairs × 2 halfwords in fast mode, 10 halfwords active in meter mode |
| Voltage and current histories | 1,312 | 2 × 328 halfwords |
| Two RGB565 rows | 1,280 | 2 × 320 halfwords |
| Both plots' prepared vertical spans | 1,052 | 2 plots × 263 columns × 2 one-byte Y coordinates |
| Normal CSV line buffer | 128 | One pending row, track bytes sent |
| Fast acquisition ring | 1,920 | 480 pairs × 4 tagged bytes |
| One shared page construction buffer | 1,024 | Reuse for writes and verification |
| **Named buffers** | **6,836** | Excludes filter state, control data, strings, alignment and stack |

These are gross sizes. Remove obsolete allocations such as the old 640-byte ADC window and duplicate 500-point histories when replacing those paths. Do not copy the new histories into every display snapshot. A full RGB565 screen would take 153,600 bytes. Keep buffers static, measure stack high-water use with simultaneous interrupts, and inspect the linker map for unexpected floating-point formatting or duplicated tables. Because fast mode lasts until reboot, the fast ring can reuse storage for retired plot buffers if needed. Finish all LCD transfers and release their buffers first. The gross total above assumes separate allocations.

### Suggested work packages

The following paths refer to the current C application. The responsibilities and interfaces above also apply if implementing from scratch. Keep hardware-specific operations separate from arithmetic and protocol code so the latter can run on a host. Follow the project's top-down layout with guarded headers, public flow before private helpers and a single owner for each state object.

### Before first installation

There is no access to a running test image on the board during this phase. Use injected ADC scans, simulated flash, a fake clock, mock USB endpoints and a host-side display buffer. Build both images and validate sizes and the application stamp before planning any hardware test.

| Order | Work and likely files | Host or build evidence |
| ---: | --- | --- |
| 1 | Define units, compiled defaults, calibration math and settings codec in `inc/wm_types.h`, `src/measurements.c` and `src/calibration.c`. Remove the factory startup workflow. | Check erased boot, optional points, arithmetic limits and known CRC vectors. |
| 2 | Replace DMA polling in `src/middle/adc.c` with two tables and completion interrupts. Separate clocks, mode transitions and consumers in `src/main.c` and `src/sys_utils.c`. | Feed tagged half/full buffers of both lengths. Verify each full scan updates metering once and each fast scan produces one pair. |
| 3 | Implement knob mapping and timer transitions in `src/middle/ppm.c` and `src/init.c`. Remove the startup guard and low-voltage alarm. Keep the tone API dormant. | Test endpoint learning, direction, deadbands, startup, ADC failure shutdown and the fixed output from fast-mode entry until reboot. |
| 4 | Implement the stream selector, capture commands and nonblocking transfers in `src/usb_cli/cli.c` and `src/middle/usb_cdc.c`. Size Embedded CLI binding storage, help output and command buffers. | Test CSV replacement and stalls. Verify fast-mode entry disables parsing across USB resets. Decode synthetic fast captures independently on the PC. |
| 5 | Add the two-page backend in `src/middle/flash.c` and addresses in `inc/wm_hardware.h`. Integrate preview, save, cancel, destruction and boot repair. | Simulate power loss at each write step. Reject all erase or write addresses outside pages 126 and 127. |
| 6 | Implement layout selection and scheduling in `src/screen/screen.c`, rendering and transfers in `src/screen/drawing.c`, `src/screen/lcd.c` and `src/middle/spi.c`. | Compare both layouts and the static mode screen against expected pixels. Verify fast mode causes no periodic redraw. |
| 7 | Integrate the existing splash generator, compiled records and streaming decoder with the new acquisition and layout code. | Check all four storage modes, palette and run bounds, complete pixel counts, version placement, two-second display time and total linked size. |
| 8 | Integrate and document the PC protocol and first installation. | Record toolchain, firmware version, flash/RAM budgets, host test results and the remaining board checks. |

The display can use synthetic history after step 1. Flash and USB work can use an in-memory configuration backend. Keep image boundary tests consistent with the selected flash layout throughout.

For this repository, run `build.bat all test` on Windows or `make all test` with Arm GNU, Python 3 and a native C compiler. Extend `tests/test_meter.c` and `tests/test_cli.c` and add isolated tests for page recovery, fast streaming and rendering. Replace expectations that depend on the retired 21 ms sampling path, automatic factory writes, voltage alarm or startup guard. Use `build.bat size` for the stamped image and `arm-none-eabi-size build/wm150.elf` for static RAM. Run `make_all.bat all test` in `bootloader` for the separate loader.

### Acceptance cases

| Host test | Expected result |
| --- | --- |
| Erased flash, first save and reboot | Boot with no factory data or settings. Check the first-board references. After explicitly clearing all current points, codes 0, 819 and 4,095 yield 0, 32 and 160 A. Power, charge, calibration and CSV work. First save produces matching pages. |
| Constant 24 V and 12 A for 100,000 full scans at 105 µs | 10.5 s, 35 mAh and 0.84 Wh. Changing the CSV period or blocking USB leaves both totals unchanged. |
| Independent step and impulse on each full-table rank | Only the corresponding filter responds. Measurement CSV preserves unfiltered extrema. Diagnostic CSV remains in rank order. |
| 10 s of on-time normal operation | 400 paired history writes and 100, 200 or 400 measurement rows at 100, 50 or 25 ms. ADC CSV yields 100 rows in a separate run. Exercise tick wrap. |
| Delayed emission and nonlinear calibration | A 107 ms first window ending at 12,307 ms prints `12307`. Each sample counts exactly once. The two-slope example yields 5.00 A. Check resets of both extrema, sums and counts. |
| CSV selection and stalls | The latest valid start replaces the prior CSV stream. A stale stop has no effect. Stall the PC while metering continues. Resume with an extended measurement window or the latest diagnostic snapshot, without a burst of old rows. |
| One-way entry from interactive mode and each CSV mode | Full DMA offsets 0 and 5 change to 0 and 30 (sequential) or 0 and 15 (dual). For each supported rate and the bare command, check timer period, ADC sampling cycles, header rate and skew, and 15 pairs per DMA half. Reject unsupported arguments without changing mode. Complete a started CSV line, discard any partial window and emit only tagged pairs after the JSON header terminator. No stale ranks or mixed data. |
| Fast mode input isolation | Deliver `start_fast` and another command in one USB packet. Send more commands including `reboot`, `start_adc` and `start_log` after entry. Exercise delays and ADC error recovery. Verify no further parser calls, side effects, echoes or prompts. |
| Fast mode USB interruptions | Close the port, reset the USB bus and reconnect while the MCU remains powered. Drop queued data and a partially acquired DMA batch. Resume with fresh 60-byte batches. No CLI initialization, greeting, status line, change in PWM or return to the full table. A simulated MCU reboot restores five-channel metering. |
| Unfiltered fast stream | Feed alternating rail codes and single-scan impulses. Recover all 12,000 pairs from 48,000 bytes with no smoothing or decimation. Check every code, wire examples, fragmented reads, CR and LF in the payload and ring wrap. |
| Fast stream loss | Remove one byte at each position and recover alignment on the next intact pair. A missing whole pair is invisible to the tags. Stall USB until the ring fills. Verify whole-pair drops internally and no text inserted into the stream. |
| PA8 release | Hold PA8 high through startup with the knob centered. Verify that metering continues with red `PWM OFF`. Exercise repeated external pulses and a scan pause, then release PA8. Check for a full low frame before the first pulse and a white pulse width afterward. |
| Normal-mode ADC failure | Test startup failure, a DMA error and an unexpected scan stall with PWM active. Verify PA8 stays low with no subsequent pulses. A constant input with valid scans and a planned flash pause must not trip the fault. Check a failed flash restart separately. |
| PWM failure and recovery | Simulate a failed PWM start and a stalled ADC. Verify red `PWM OFF` replaces the full white pulse width without needing another ADC scan. Restore ADC updates, move the knob and change layouts. PA8 stays low and the fault stays red. Only a healthy reboot restores pulses and white text. |
| Knob movement in PC STREAM MODE | Enter with 1,740 µs commanded. Keep that width and learned endpoints unchanged until MCU reset. After reboot, use a fresh knob reading and the initial endpoints. |
| Freeze normal drawing for 135 ms | Five or six history entries arrive depending on phase. Resume at the newest data without a backlog of frames. |
| Boot font policy | Verify the blank default is 2. Exercise both random outcomes and both fixed policies. Start PB0 low and finish the splash at 2,048, then start high and finish at 2,047. Expect large then small. Move the knob after boot and verify the layout stays fixed. Save calibration and confirm the original policy survives in both mirrors. Reject policy bytes 4–255 even with a valid CRC. |
| Plot startup, ring wrap and layout change | With a full ring, show the latest 263 or 119 consecutive entries one per column. The newest remains at X = 319. Check both traces share indices and scale only upward. |
| Screen edges and rate limits | Verify rules at Y = 100, 201, 225 and X = 120 for power. Verify 0 and 199 fill pixels, readable over-range numbers, clipped traces, all unit glyphs, 5 Hz numbers and 10 Hz animations. |
| Boot presentation and alarm removal | Inject all 32 combinations of the five ADC low bits. Verify the global seed and selection order. Exercise empty, single and multiple splash lists. Verify 2,000 ms after the version overlay. Verify PB11 remains inactive during startup, low voltage, calibration, normal use, faults and fast streaming. |
| Flash capacity | For each supported layout check the linked start, vector table, stamped image, loader limits and updater limits agree. Settings pages must survive the largest permitted update. |
| Interrupted save, either page corrupted, both invalid, unsupported version | Recover the newest valid settings, repair only the intended mirror, handle newer schemas explicitly and use compiled defaults when necessary. Interrupt after erase, during payload and after CRC on both pages. |
| Individual calibration edits | Verify fractional ADC points survive a Q12.4 round trip. Clear B and then A with a measured zero present. Check the nominal voltage slope and the 160 A full-scale current rule. Clear zero, cancel, then repeat and save. Verify only the selected points change. |
| Calibration lifecycle | Capture zero and references in mV or mA, preview, cancel, save, restart, destroy and restart on simulated flash. Verify layout is independent of pending calibration and all writes stay within pages 126 and 127. |

### After first installation

Only after the planned erase and installation of the new loader and application can the following checks be made on this unit. Keep these results separate from host simulation.

1. Verify bootloader handoff, fresh-device startup, CDC enumeration, HID updates that retain settings and reset recovery. Confirm flash save duration, gap accounting and PWM behavior across a save.
2. Verify the PA8 waveform with the driven load disconnected. Check first pulse, travel, response, entry into PC STREAM MODE, pulse hold through USB interruptions, reboot and complete PWM shutdown on unexpected normal-mode ADC failure. Measure ADC timing, channel settling, zero offsets, reference accuracy and charge drift against known inputs.
3. In meter mode combine 25 ms logging, large plot changes and knob movement. Confirm the buzzer stays silent. Measure maximum ISR time, dropped scans, stable PWM framing, 10 Hz animation, USB response and stack margin.
4. In PC STREAM MODE confirm the fixed label, no meter redraws and correct voltage/current order. Run a long capture for each build with the [PC counter](../tools/fast_stream_test.py). Divide complete decoded pairs by the actual elapsed time after warm-up. A nominal 600 s yields 30,000,000 pairs at 50 kHz, 60,000,000 at 100 kHz or 120,000,000 at 200 kHz. Report the observed rate and tag mismatches. Clock differences and buffering affect the count, and valid tags alone cannot prove continuity. Confirm that host commands and USB reconnects leave the mode unchanged. Reboot the MCU to verify normal startup.
