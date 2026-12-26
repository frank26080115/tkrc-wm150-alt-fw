# WM150 application firmware implementation plan

**Status — Design for review, 26 December 2026.** Target the ToolkitRC WM150 with a GD32F103CBT6, a 320 × 240 LCD, one rotary potentiometer, a servo signal output and USB device support. This document replaces the short design brief for planning. It describes the intended application and identifies differences from the existing v2.0 build. It does not establish compatibility with other board revisions.

The meter measures battery voltage and load current, calculates power and accumulated charge, plots recent measurements, generates a servo pulse from the knob, and streams measurements to a PC over USB. A slow LCD or disconnected PC must never set the measurement rate.

**How to use this plan.** The decision table lists open questions and links to the affected sections. Treat the requested behavior as the baseline. Items marked **Proposed** and the answers in D1–D10 are working assumptions. Timings are calculated targets pending measurements on the board.

[Decisions](#1-decisions-to-resolve) · [Hardware and startup](#2-target-and-execution-model) · [Sampling](#3-acquisition-filtering-and-timekeeping) · [Calibration math](#4-calibration-and-measurement-arithmetic) · [Servo](#5-servo-pulse-generation) · [Screen](#6-display-and-rendering) · [USB and commands](#7-usb-console-logging-and-calibration) · [Storage](#8-non-volatile-storage-and-recovery) · [Work packages and tests](#9-implementation-sequence-and-verification)

## 1. Decisions to resolve

The first four decisions affect stored data, user commands or electrical output. Resolve them before committing a flash format or testing with a connected load. Other work can proceed with the proposed defaults.

| ID | Question for the owner | Proposed answer and consequence |
| --- | --- | --- |
| [**D1**](#memory-ownership) | May the application replace the old settings on page 126 and claim page 127? What must survive a return to stock firmware? | Inspect and archive both pages first. Page 127 has no confirmed prior use. Migrate recognized page 126 data only under an agreed ownership policy. See section 8. |
| [**D2**](#conversion-model) | Are the current command arguments in mA? How much ADC precision should calibration preserve? | Use integer **mA** for current and **mV** for voltage. The brief says mV for both current commands, in conflict with its record format. Preserve fractional ADC counts in storage. See sections 4 and 7. |
| [**D3**](#power-and-accumulated-charge) | What should happen without valid current calibration? Should changes made during calibration affect accumulated charge? | Allow USB calibration and ADC diagnostics. Show unavailable fields explicitly. Integrate using the current preview only from the instant it takes effect. See section 4. |
| [**D4**](#5-servo-pulse-generation) | Confirm knob direction, endpoint seeds, acceptable response time, first pulse and behavior on ADC failure. | Keep low ADC = long pulse. Start at the first measured position without arming. Bench-tune the strong filter and endpoints. Decide fault behavior separately. See section 5. |
| [**D5**](#scan-definition) | Does one DMA “round” mean five conversions or the current 64 scans? What noise and settling targets apply? | One five-channel scan. Update every filter and integrate charge every 105 µs. Measure the interrupt budget and step responses. See section 3. |
| [**D6**](#layout-selection-and-text) | Should both layouts show eight seconds? Are small and large text sufficient as the first two layouts? How should users select them? | Same time span, two text sizes, voltage above current, selection over the existing USB console. See sections 6 and 7. |
| [**D7**](#layout-selection-and-text) | Keep the power divider at X = 120 or provide exactly 200 fill pixels? What should overflow look like? | Keep the divider and clamp to 199 pixels. Cap each trace at its highest scale, with the numeric value still visible. See section 6. |
| [**D8**](#measurement-csv) | Should logging average ADC codes or individually calibrated samples? Is a window-end timestamp acceptable? | Convert the mean raw code once, timestamp the window boundary, and print cumulative mAh to three decimals. These choices affect PC analysis. See section 7. |
| [**D9**](#console-and-stream-states) | Should both streams coexist? Should the interval persist, and how should a slow PC be handled? | One stream at a time, 100 ms default on each start, optional interval argument, ordered whole records and an explicit loss count on stop. See section 7. |
| [**D10**](#boot-selection-and-write-order) | Retain the existing low-voltage alarm, startup tones and splash? Are short gaps during flash saves acceptable? | Preserve these existing features independently of servo control. Stop acquisition deliberately for flash operations unless uninterrupted capture is required. See sections 2 and 8. |

## 2. Target and execution model

### Hardware and compatibility

| Resource | Contract |
| --- | --- |
| Processor | Cortex-M3, 72 MHz from an 8 MHz crystal. AHB/APB1/APB2 run at 72/36/72 MHz. Use fixed-point arithmetic in the acquisition interrupt. |
| Memory | 128 KiB internal flash in 1 KiB erase pages, 20 KiB SRAM. The application slot is only 57 KiB. Section 8 gives all boundaries. |
| Boot | Existing HID v4 loader jumps to `0x08009000`. Retain clock validation and reuse, relocated vectors, the 16-byte `WMF1` / `W150` length and CRC header at image offset `0x104`, and the stamped binary build. |
| ADC | 12-bit ADC0, 12 MHz, continuous five-rank scan into DMA0 channel 0. |
| Servo | PA8, TIMER0 channel 0, 1 MHz counter, 20 ms period. The bootloader uses PA8 as an input before handoff. |
| Display | Landscape RGB565. SPI1 at 18 MHz, 16-bit words, PB13 clock, PB15 data out, PB12 active-low chip select, PB2 command/data. PB14 is configured as input. DMA0 channel 4 is the proposed TX channel. Verify sustained writes on the board. |
| USB | Dedicated USBD peripheral at 48 MHz, PA11 D− and PA12 D+. Application CDC ACM virtual serial port, 64-byte bulk packets. Bootloader HID is a separate interface used during boot. |
| Alert | Existing PB11 output sequenced by TIMER2. No dependence on servo position. |

### Startup and ownership

1. Validate the inherited clock configuration or establish it on standalone reset. Start the application millisecond clock and board peripherals. Preserve the USB detach and reattach sequence so a host can switch from HID to CDC.
2. Read both settings pages and, if needed, the factory record. Resolve recovery before starting normal sampling. Keep diagnostic commands available if configuration is incomplete. Remove the existing automatic factory calibration and page 13 write path.
3. Prepare the display and the stopped servo timer. Calibrate the ADC peripheral, arm circular DMA, then start conversion. Seed filters from the first complete scan. Establish the measurement time origin, publish the first snapshot and start the servo as specified in section 5.
4. Run the foreground loop cooperatively. Service USB input and pending output, apply completed calibration requests, update the display state, and submit ready LCD transfers. Sleep until an interrupt only when there is no immediate work.

| Execution context | Owns | Constraints |
| --- | --- | --- |
| ADC DMA interrupt | Scan sequence, filter states, raw statistics, charge, paired history writes, knob tracking and timer compare updates | Bounded work. No strings, allocation, display calls, flash writes or host waits. |
| SysTick | Monotonic 32-bit millisecond tick | Remove the old 1 ms measurement and integration call. |
| USB and LCD interrupts | Endpoint state and transfer completions respectively | Hand data or completion flags to foreground code. Never parse commands in an interrupt. |
| Foreground | Settings, calibration calculations, CLI, CSV formatting, rendering and bus ownership | Never modify an active ADC input buffer, completed report in use, or in-flight LCD buffer. |

**Proposed.** Keep a single writer for each mutable object. Publish a complete scan snapshot including sequence, timestamp, five filtered readings, active calibration revision, charge and pulse width. Use a short interrupt-masked copy or a validated sequence counter for readers. A 64-bit charge read requires a coherent snapshot on this 32-bit core. Publish prepared calibration coefficients at a scan boundary. Keep USB critical sections and display handoffs short enough to service ADC DMA.

**D10 — Existing behavior.** Preserve the splash and startup tones unless removed explicitly. Retain the low-voltage alarm's separate 100 ms check, 6,000 mV threshold, 300 mV recovery hysteresis, auxiliary threshold of 2,000 mV and 22 consecutive qualifying checks. Trigger below both thresholds. Clear above either recovery threshold. Keep the existing PA3 conversion and 64-sample voltage windows for the alert if exact compatibility is required. The physical PA3 signal is unconfirmed. No servo arming or knob warning survives this redesign. The new screen has no alternating Wh field, analog needle or three legacy power bars.

## 3. Acquisition, filtering and timekeeping

### Scan definition

A conversion is one ADC reading. A scan is one pass through all five inputs in the order below. A history entry pairs two filtered values from one scan. A logging window groups many raw scans. Only the screen renderer groups history entries into pixel columns.

Keep the existing ADC clock, sequence and 239.5-cycle sample setting. With 12.5 conversion cycles, one conversion takes 252 / 12 MHz = 21 µs. One scan takes 105 µs, or about 9,524 samples/s **per channel**. The five inputs are sequential. The current sample follows the main voltage sample by 21 µs.

| Rank | Pin / ADC input | Meaning | Proposed low-pass time constant |
| ---: | --- | --- | ---: |
| 1 | PA3 / IN3 | Auxiliary input used by the voltage alert | 20 ms |
| 2 | PA4 / IN4 | Main battery voltage | 10 ms |
| 3 | PA6 / IN6 | Load current | 10 ms |
| 4 | PA7 / IN7 | Unidentified input, retain in diagnostics | 20 ms |
| 5 | PB0 / IN8 | Servo potentiometer | 250 ms |

**D5 — DMA granularity.** The current application polls 320 halfwords containing 64 interleaved scans. Its transfer interrupts are disabled. Enabling only the full-transfer interrupt on that buffer would give a callback every 6.72 ms. The proposed implementation uses `uint16_t scans[2][5]` in circular mode. Half-transfer completes scan 0 and full-transfer completes scan 1. Process the finished half while DMA fills the other. Each callback consumes five raw codes exactly once. Keep the ADC conversion rate unchanged. Update the startup wait so it does not poll a completion flag already cleared by the ISR.

Each channel must have its own filter constant, even when defaults coincide. Use the following proposed first-order low-pass filter. Calculate its coefficients outside the interrupt.

`filtered += alpha × (raw − filtered)`, where `alpha = 1 − exp(−105 µs / tau)`.

Seed from the first valid sample. Retain fractional ADC counts internally, for example with 16 fractional bits and a signed 64-bit intermediate for the correction. Round only at a defined output boundary. Verify small steps eventually move the filter. The proposed 10 ms and 250 ms filters reach about 95% of a step in 30 ms and 750 ms respectively. These are initial tuning values.

### Data paths

| Consumer | Input | Update |
| --- | --- | --- |
| PC measurement statistics | Every raw PA4 and PA6 code | Each completed scan, independent of filtering |
| Charge | Calibrated current from each scan | Each completed scan, see section 4 |
| Servo | Filtered PB0 | Update compare value per scan, latch on timer rollover |
| Plot history | Filtered PA4 and PA6 | One simultaneous pair every 25 ms |
| ADC debug CSV | Latest five filtered ADC codes | Every 100 ms while enabled |
| Text / graphical elements | Coherent filtered values converted to engineering units | Latch numbers every 200 ms, render animation every 100 ms |

The old 21 ms Kalman update, separate current text smoothing and 100 ms sampling of the displayed voltage would add unintended delays. Replace them on these paths. Keep any legacy alert sampling independent.

**Proposed scheduling.** Use the millisecond tick for wall-clock deadlines and the scan period for integration. Test elapsed time with unsigned subtraction across tick wrap. Advance each regular deadline by its period. Use the first completed scan at or after each 25 ms deadline for history. At nominal rates a 25 ms interval contains about 238 or 239 scans. A fixed divisor of 238 would introduce drift. A delayed screen must skip obsolete frames and render the latest snapshot. Never synthesize missing measurements by repeating one late sample.

At 72 MHz the nominal scan budget is **7,560 CPU cycles**. Target under 1,890 cycles on average for acquisition, including the amortized cost of window closure. Measure worst-case latency plus processing at coinciding deadlines. It must be below 105 µs with USB, tones and LCD active. Detect DMA errors, unexpected half order, pending completions that indicate overrun and a stopped scan counter. Count faults, invalidate affected intervals, and restart from a complete scan. If necessary, batch sequential scans into larger DMA halves and process each in order. That changes latency and requires revisiting D5.

### History

Maintain two `uint16_t[328]` circular arrays, one shared next-write index, a valid count and a monotonically advancing pair counter. Store both values before publishing the index. The arrays occupy **1,312 bytes**. They hold 8.200 s of intervals at 40 Hz. The oldest and newest of 328 consecutive points are 8.175 s apart.

**Proposed representation.** Store filtered ADC counts with four fractional bits (unsigned Q12.4, code × 16, range 0–65,520). Convert through the active calibration when rendering. This avoids overflowing a 16-bit mA field above 65.535 A and allows a calibration preview to reproject recent history. Store invalid gaps separately or use `0xFFFF` as the missing-sample marker. Never plot a missing entry as zero.

## 4. Calibration and measurement arithmetic

### Conversion model

Each of voltage and current must support an optional zero and two optional reference points, A and B. A reference is usable only when **both** its ADC value and its physical value are nonzero. A zero calibration is a separate observation at zero physical input. A genuine ADC code of zero can be valid for this observation.

**D2 — Proposed units.** Use mV and mA in unsigned 32-bit fields. Represent each persisted ADC value as unsigned Q12.4, the same format as history. A stored value of 16,000 means 1,000 ADC counts. A presence bit per zero point distinguishes measured zero from absent zero. Debug CSV always reports ordinary integer ADC counts. Confirm this encoding before freezing format version 1.

**D3 — Proposed conversion rules.** Resolve each channel independently. Let `x` be its ADC value and `z` its recorded zero, or zero counts when no zero is present.

| Usable references | Transfer function |
| --- | --- |
| A and B | Linear from `(z, 0)` to A, then linear from A to B. Continue the A–B slope above B. |
| Only A or only B | Linear from `(z, 0)` through that point. Continue the same slope above it. |
| Neither, voltage | Retain the stock nominal slope of `19,875 / 1,536` mV per ADC count, applied to `max(0, x − z)` in ordinary counts. This gives approximately 52,987 mV at code 4095 with zero offset. |
| Neither, current | Current, power and charge are unavailable. Keep voltage, servo, CLI, calibration and ADC diagnostics functional. Show dashes in unavailable fields and reject `start_log` until current has a valid slope. |

For a segment with endpoints `(x0, y0)` and `(x1, y1)`, use `y = y0 + (x − x0) × (y1 − y0) / (x1 − x0)`. Clamp below zero to zero. Require positive ADC spans and increasing physical references in A/B order. Treat a partially populated pair as unusable and reject a new inconsistent record. Allow an absent point as an all-zero pair. Reject arithmetic overflow, impossible ADC codes and duplicate endpoints. Precompute slopes outside the ISR and compare fixed-point results against a high-precision reference in tests.

For example, take zero at 100 counts, A at 1,100 counts and 5,000 mA, and B at 1,600 counts and 10,000 mA. At 600, 1,350 and 2,100 counts the results are 2,500, 7,500 and 15,000 mA respectively.

### Power and accumulated charge

- Compute live power from calibrated filtered voltage and current. `P_mW = (uint64_t)V_mV × I_mA / 1,000`. At 50 V and 160 A the intermediate is 8,000,000,000. A 32-bit multiply would overflow. Keep full precision for the bar and round separately for text.
- Charge must accumulate in the DMA completion path. **Proposed** input is the calibrated, unsmoothed current for each completed scan. Accumulate `I_mA × 105` in a 64-bit mA·µs total at the nominal scan rate. Divide by 3,600,000,000 for mAh only when reporting. Use the measured scan interval if the actual ADC timing differs. Do not truncate each increment to mAh.
- Start at zero on boot. Stop and start of logging leave the total intact. Apply changes to calibration prospectively. A cancel restores coefficients but cannot undo charge already integrated under the preview. While current is unavailable, accumulate nothing. Flag gaps and never backfill them with the last current.
- Verify zero-load drift. Clamping each noisy raw sample to zero can bias the integral upward. If significant, decide whether to integrate filtered current or compensate offset before clamping. Record the chosen behavior in the accuracy tests.

## 5. Servo pulse generation

PA8 must generate a single 50 Hz servo signal with **900–2,100 µs** high time. Retain TIMER0 CH0 in PWM mode, 72 MHz timer input, prescaler 71, reload 19,999, and shadowed compare updates. The counter advances once per microsecond.

**Intentional behavior change.** Remove the old 1,100 µs startup guard, arming prompt, knob warning, mandatory endpoint calibration and guard-dependent suspension of metering. Document the consequence next to the enable call. Use a comment like the following.

```c
/* Intentional direct servo output. The first pulse follows the knob,
 * even at full travel. There is no arming step or startup warning. */
```

**D4 — Proposed mapping and response**

1. Seed the strong channel filter from the first complete scan. Before enabling the output, load the initial compare from that value so no previous fixed-width pulse precedes it. Start independently of the measurement calibration and USB state.
2. Start with compile-time endpoint estimates. Use 100 and 3,900 counts as **simulation fixtures** pending measurements of actual knobs. Track the minimum and maximum of the filtered position for this boot. Expand the span when a new extreme is observed. Never write learned endpoints to flash. Initial estimates too far outside actual travel can prevent reaching the limits, so check both ends on hardware.
3. Let `u = clamp((filtered − low) / (high − low), 0, 1)`. Require `high > low`. Give each end a 3% deadband. Define `t = clamp((u − 0.03) / 0.94, 0, 1)` and set `pulse_us = round(2100 − 1200 × t)`. This preserves the observed inverse knob direction. For the fixture above, 214 counts or less gives 2,100 µs, 2,000 gives 1,500 µs and 3,786 or more gives 900 µs.
4. Measure response to rapid knob travel and noise with the output connected to a scope and the driven load disconnected. Confirm direction, endpoint seeds, filter lag, whether outlier rejection is needed for learning, and what to do if ADC updates stop. The timer naturally repeats the last compare until software changes it. The current application forces its minimum on ADC failure. This fault policy is separate from startup and remains open.

## 6. Display and rendering

### Pixel contract

Coordinates are zero-based and inclusive. The origin is at the top left. X runs from 0 through 319, Y from 0 through 239. Common background is black. Rules and default text are white. Draw numeric voltage and its trace in yellow, numeric current and its trace in cyan `#40DFFF`, and power text and fill in magenta. RGB565 values using truncation are `0x0000`, `0xFFFF`, `0xFFE0`, `0x46FF` and `0xF81F` respectively.

```text
            x=0              x=D                              x=319
 y=0..99     voltage text     | voltage history (newest at right)
 y=100       ------------------------------------------------------
 y=101..200  current text     | current history (newest at right)
 y=201       ------------------------------------------------------
 y=202..224  power W    | continuous power bar
 y=225       ------------------------------------------------------
 y=226..239  capacity mAh          elapsed time        pulse width us
                        ^
                power divider x=120
```

| Element | Required region | Proposed placement |
| --- | --- | --- |
| Two plot bands | Y = 0–99 and 101–200, each 100 px high | Voltage above current. Use the same divider X = D in both. |
| Horizontal rules | Y = 100, 201 and 225 | White from X = 0 to 319. |
| Power text | X = 0–119, Y = 202–224 | Center 8 × 16 text vertically and horizontally. Always append `W`. |
| Power divider and fill | X = 120 rule, X = 121–319 fill, Y = 202–224 | Always restore the unused portion to black when the bar shrinks. |
| Bottom bar | Y = 226–239, 14 px high | 5 × 10 white text at Y = 228–237. Capacity left, elapsed time centered, pulse width right. |

### Layout selection and text

**D6 — Proposed.** Implement two layouts with one renderer. A layout descriptor supplies the scale and shared divider. One byte selects both voltage and current fonts. Default to small. A change of layout redraws the complete screen, retains history and scale, and preserves the latest numeric snapshot.

| Preference | Cell | Six characters | Divider D | Plot X range | Plot width |
| --- | ---: | ---: | ---: | --- | ---: |
| 0, small | 8 × 16 | 48 px | 56 | 57–319 | 263 px |
| 1, large | 32 × 64 | 192 px | 200 | 201–319 | 119 px |

Use the 8 × 16 bitmap at 1× or 4× integer expansion. Reserve four pixels on each side of a six-cell string such as `160.0A` or `50.00V`. The small size also sets the power font. Right-align values and center them vertically. If a different cell width is chosen, recompute `D = 6 × cell_width + 8` and `plot_width = 319 − D`. The existing 10 × 20 table lacks `V`. The 5 × 10 table lacks `h` and `u`. Supply missing footer glyphs or agree on different unit labels.

**Proposed formatting.** Show voltage with two decimals and current with two below 100 A, one from 100 A upward. Reduce precision after rounding when needed to fit six cells including the unit. For power, the value must use at most four characters including the decimal point, with at most one fractional digit. Use tenths through `99.9W` and whole watts from `100W` through `9999W`. Round before choosing a format. Use `OVRW` when the rounded integer no longer fits. Show whole `mAh`, `HH:MM:SS` since boot and the commanded pulse in microseconds (for example `1500us`). Erase any unused cells on shorter replacements.

**D7 — Power bar.** For nonnegative power in watts, the requested width in pixels is `200 × sqrt(P / 8000)`. There are **199** drawable pixels to the right of the divider. Use `w = min(199, floor(sqrt(P_mW / 200)))`, implementable with integer square root. Draw no pixels at zero and otherwise fill X = 121 through `120 + w`. At 500, 2,000 and 8,000 W, widths are 50, 100 and 199. This reaches the physical limit at 7,920.2 W. Moving the divider to X = 119 would allow exactly 200 pixels with first fill at X = 120.

### Time and amplitude mapping

**Proposed.** Show the newest 320 of 328 history entries in both layouts. These slots cover 8.000 s, with 7.975 s between the first and last sample timestamps. At each 100 ms animation step four new history entries normally arrive. Changing font size must not stretch the time represented by a sample.

- For plot width `W` and zero-based column `j`, use chronological slots from `floor(320 × j / W)` inclusive to `floor(320 × (j + 1) / W)` exclusive. This covers every slot once. Small layout uses one or two samples per column, large uses two or three. Leave unfilled history blank on the left during startup.
- Draw each column's minimum through maximum and connect the previous column's last point to this column's first. Break continuity at missing data. This preserves extrema **of the recorded history**. A transient between 25 ms captures can still appear only in the raw USB statistics.
- Start at 10 A and 10 V. Independently advance to the smallest adequate range whenever a recorded filtered value exceeds the current limit. Current must use 10, 20, 40, 80, 160 A. Voltage must use 10, 25, 50 V. Track peaks at insertion so an intervening peak survives a skipped redraw. Never decrease the range during the session. Omit scale labels. Clip excess values to the top edge.
- Map a physical value to `Y = band_bottom − round(99 × clamp(value / limit, 0, 1))`. Reproject all visible points after a range or calibration change. Keep each frame's settings and range fixed throughout rendering.

### Rendering schedule and bandwidth

Latch **all numeric text** together at most once per 200 ms, even when repainting sooner. Update plots and power bar every 100 ms. Use an immutable snapshot per frame. The bar may move between changes of the wattage text. Drawing must never hold a lock across a 25 ms history interval.

**Proposed.** Capture the history cursor, count, total writes and calibration revision briefly. Build per-column Y spans outside the critical section. The eight spare slots protect a 320-entry view for eight more insertions. If more than eight writes occurred during preparation, or the history was reset, discard the result and retry from the latest view.

Stream RGB565 rows with two 320-word buffers, reserving the LCD bus until the final word shifts out. While DMA sends one row, prepare the other. Set the address window once per rectangle. Handle receive-side data or use a verified transmit-only SPI mode. A DMA completion frees the source buffer but does not guarantee the final SPI bit has left the pin. Release chip select only after the peripheral is idle. Validate continuous chip select on the panel.

At 18 MHz the minimum wire time is `pixel_count × 16 / 18,000,000` seconds. Both small-layout plots take **46.76 ms** together, both large-layout plots **21.16 ms**, a full screen **68.27 ms**. These exclude command overhead and CPU work. Repaint only changed rectangles, especially text. If still busy at the next animation deadline, coalesce to the newest frame and count the miss. Never queue an unbounded sequence of redraws.

## 7. USB console, logging and calibration

Use the existing USB CDC ACM virtual COM port and Embedded CLI. The current development identity is `28E9:018A`. Use a USB data cable and 115200, 8N1, local echo off. Baud selection does not change the ADC clock. Accept CR, LF and CRLF as one command terminator. Retain `version`, `help` and `reboot`. The latter uses `NVIC_SystemReset()` and the usual bootloader entry checks.

### Console and stream states

**D9 — Proposed protocol.** The console has three mutually exclusive states. It starts in interactive mode. Use ASCII decimal numbers with a period as decimal separator, comma-separated fields, no spaces, and CRLF line endings. Do not send a CSV header unless the PC contract is changed. Echo, prompts, help and unrelated status messages must stay out of the data stream.

| Input | State transition and result |
| --- | --- |
| `start_log` or `start_log 25`, `start_log 50`, `start_log 100` | From interactive to measurement CSV. Default 100 ms. Reject other periods. Start a fresh window. |
| `end_log` | From measurement CSV to interactive. Stop accepting new windows and discard the unfinished interval. |
| `start_adc` | From interactive to ADC CSV, fixed 100 ms period. No calibration required. |
| `end_adc` | From ADC CSV to interactive, with the same stop semantics. |
| `layout` | Proposed interactive query. Return active and saved sizes. |
| `layout small` or `layout large` | Proposed immediate preview. Use one common preference for voltage and current. |
| `layout_save` | Proposed explicit persistence of the previewed size with the last committed calibration. Do not commit trial calibration points. |

On a successful start, finish the command echo and send `OK` followed by CRLF before the first interval begins. Suppress the prompt. The first data row follows one complete interval. While streaming, parse only the exact matching stop command, without echo. Ignore other lines. Consume input even if the IN endpoint is busy. Finish the current row and drain completed rows in order before `OK dropped=N` and the interactive prompt. Invalid interactive arguments return `ERR` plus a short reason without changing state. Clear partial input, queued output and the logging session on USB reset, reconfiguration or a detected port close. Never require DTR for clients that omit it.

### Measurement CSV

| Column | Name | Source and format |
| ---: | --- | --- |
| 1 | `millis` | Unsigned decimal milliseconds since application startup, modulo 2³² |
| 2 | `avg_V` | Voltage converted from the window mean ADC code, V, two decimals |
| 3 | `avg_A` | Current converted from the window mean ADC code, A, two decimals |
| 4 | `min_V` | Voltage at minimum raw voltage code, V, two decimals |
| 5 | `max_V` | Voltage at maximum raw voltage code, V, two decimals |
| 6 | `min_A` | Current at minimum raw current code, A, two decimals |
| 7 | `max_A` | Current at maximum raw current code, A, two decimals |
| 8 | `charge_mAh` | Cumulative charge at the same boundary, proposed three decimals |

Example row

```csv
12300,24.08,5.03,24.00,24.15,4.91,5.18,17.125
```

Maintain the following independent state **for each** of PA4 voltage and PA6 current. Update from the unfiltered 12-bit code for every completed scan. Keep both channels in the same window.

| Field | C type | Initial / reset value | Per-scan update |
| --- | --- | ---: | --- |
| minimum | `int16_t` | −1 | Replace if unset or sample is lower |
| maximum | `int16_t` | −1 | Replace if unset or sample is higher |
| sum | `uint32_t` | 0 | Add raw ADC code |
| count | `uint32_t` | 0 | Increment once |

**D8 — Proposed definition of a report.** A report is produced when its window closes. For a start tick `T` and period `P`, include scans timestamped in `[T, T + P)`. At the first scan at or beyond the end, publish the old statistics, accumulated charge through the included scans and scheduled end timestamp **before** processing the boundary scan. Reset both accumulators immediately and include that scan in the new window. A blocked USB write must never extend a measurement window. If literal transmit time is needed, agree on a separate field or capture arrival time on the PC.

Preserve the fraction in `sum / count` until calibration. Convert the mean, minimum and maximum independently. With two different slopes, converting the mean differs from averaging converted samples. For the current example in section 4, equal numbers of codes 600 and 1,600 average to code 1,100, giving **5.00 A** by this rule and **6.25 A** by averaging the two calibrated currents. This is why charge may differ from the integral of the reported means. If the PC requires the latter definition, add a separate sum of calibrated per-scan values.

The nominal 100 ms window contains about 952–953 scans. Even 1,000 full-scale codes total only 4,095,000. Close windows on time regardless of transport state. Never divide by zero or convert an unset extremum. Omit empty or faulted windows and increment the loss count. Accumulate charge continuously, independent of logging. Decimal output can be produced with integer formatting to avoid pulling floating-point printf into flash.

### ADC diagnostic CSV

Every 100 ms send the boundary timestamp followed by the latest **filtered** ADC codes in rank order. Round and clamp to 0–4,095. Print each as an unsigned base-10 16-bit value. No engineering conversion, window extrema or charge fields appear here.

```text
millis,PA3_IN3,PA4_IN4,PA6_IN6,PA7_IN7,PB0_IN8
12300,3400,1861,1102,16,2000
```

The first line above explains the fields. Only the second line is a wire example.

**Proposed transport.** Copy completed windows to an eight-record, single-producer/single-consumer queue. Format in the foreground. Retain the byte offset across partial 64-byte endpoint writes. With a full queue, drop the newest complete report, count it and start the next window normally. Never truncate a line to make room. Test more than 200 ms of host backpressure at 25 ms and require the graph, charge and servo to continue. The existing CLI waits for pending output before reading new input. Split stream control from that output path so a busy host cannot postpone handling the stop command.

### Calibration commands

Operate on a RAM working copy with a separate last-committed copy. Commands run in interactive mode. Express command arguments as positive decimal integers without suffixes. Treat the current unit in D2 as pending confirmation.

| Command | Argument | Action |
| --- | --- | --- |
| `calib_volt_zero` | None | Capture PA4 at zero applied voltage. |
| `calib_volt_a` | mV | Capture PA4 at reference A. |
| `calib_volt_b` | mV | Capture PA4 at reference B. |
| `calib_curr_zero` | None | Capture PA6 at zero current. |
| `calib_curr_a` | mA | Capture PA6 at reference A. |
| `calib_curr_b` | mA | Capture PA6 at reference B. |
| `calib_view` | None | Show active zeros and pairs, ADC units, physical references, source, unsaved changes and storage health. |
| `calib_save` | None | Validate and mirror the working calibration, preserving the last committed layout. Report success only after verification. |
| `calib_cancel` | None | Restore the most recent committed calibration or the boot defaults when no record exists. Leave the layout preview alone. |
| `calib_destroy` | None | Erase and verify both application settings pages. This also deletes the layout preference. Preserve factory data. Rebuild defaults on the next boot. |

**Proposed capture procedure**

1. The operator establishes a stable known input and submits the command. Capture a fresh 100 ms of raw codes for the requested rank, using a nonblocking request to the acquisition task. Reject changes, saves and stream starts while capture is pending. Abort on scan failure or USB session loss.
2. Compute `round(16 × sum / count)` in wide arithmetic. Reject missing or faulty scans, saturation at the upper rail, invalid units, overflow and inconsistent points. Code zero is allowed for a zero capture. Report the observed minimum and maximum so the operator can assess stability. Establish an acceptable noise span from bench measurements before adding an automatic rejection threshold.
3. Apply the candidate coefficients together at the next scan boundary, then report the accepted values. On failure retain the previous working copy. Let the operator check the screen or start and stop a log before saving. Page 13 must remain untouched throughout.
4. To replace an old curve whose other point would conflict with the new one, a way to clear one optional point is needed. **D3 extension for review.** Consider adding `calib_clear volt|curr a|b|zero` as a RAM-only operation. Do not overload a zero reference argument or require `calib_destroy` for editing a point.

After successful destruction, invalidate the committed RAM copy, keep the current measurement coefficients only until reboot, and reject subsequent save attempts until reboot. Report the partial outcome if either erase fails. A surviving valid page will restore its peer on reboot. A reset during destruction may therefore preserve the old settings.

## 8. Non-volatile storage and recovery

### Memory ownership

All ranges below are half-open. Addresses are byte addresses, page numbers are zero-based and each page is 1,024 bytes.

| Start | End exclusive | Pages | Owner |
| --- | --- | --- | --- |
| `0x08000000` | `0x08003400` | 0–12 | HID bootloader |
| `0x08003400` | `0x08003800` | 13 | Factory calibration, read-only in this design |
| `0x08003800` | `0x08009000` | 14–35 | Reserved, preserve |
| `0x08009000` | `0x08017400` | 36–92 | Application image including its header |
| `0x08017400` | `0x0801F800` | 93–125 | Unassigned to this design, preserve |
| `0x0801F800` | `0x0801FC00` | 126 | Main configuration |
| `0x0801FC00` | `0x08020000` | 127 | Backup configuration |

**D1 — Migration decision.** Stock page 126 starts with ten little-endian halfwords. The marker at `+0x12` is `0x0034`. The new format replaces that record. The update file does not reveal page 127 contents. Before a first hardware migration, inspect and archive both pages and confirm the ownership policy. Returning to stock may cause the stock firmware to overwrite the new main page. Keep the archived data outside the device.

For the first migration, the proposal permits automatic takeover of blank pages and an identified stock page 126 with an erased tail once migration is authorized. Preserve unknown contents and unsupported newer formats, report a conflict and run from the best available RAM configuration until ownership is resolved. Do not classify every CRC failure as permission to erase an unfamiliar page. The recovery rules below apply to pages assigned to this format.

### Proposed version 1 page layout

Both pages must be byte-for-byte mirrors after a successful save. Encode little-endian fields explicitly. Use `0xFF` for all reserved bytes. The generation counter resolves interrupted saves where both pages are valid but different. It changes independently of the schema version.

| Offset | Size | Encoding and meaning |
| --- | ---: | --- |
| `0x000` | 4 | `uint32_t` magic `0x35314D57`, ASCII `WM15` in byte order |
| `0x004` | 4 | `uint32_t` configuration version, initially 1 |
| `0x008` | 4 | `uint32_t` generation, initially 1, incremented on each changed save |
| `0x00C` | 1 | `uint8_t` shared font preference, 0 small or 1 large |
| `0x00D` | 1 | Zero presence flags, bit 0 current, bit 1 voltage, other bits zero |
| `0x00E` | 2 | Reserved |
| `0x010` | 2 | Current zero, `uint16_t` Q12.4 ADC value |
| `0x012` | 2 | Reserved, stays distinct from the stock marker |
| `0x014` | 2 | Voltage zero, `uint16_t` Q12.4 ADC value |
| `0x016` | 2 | Reserved |
| `0x018` | 8 | Current A |
| `0x020` | 8 | Current B |
| `0x028` | 8 | Voltage A |
| `0x030` | 8 | Voltage B |
| `0x038` | 964 | Reserved through `0x3FB` |
| `0x3FC` | 4 | `uint32_t` CRC-32 over the preceding 1,020 bytes |

Each eight-byte point contains `uint32_t` mA or mV at +0, `uint16_t` Q12.4 ADC value at +4 and two reserved bytes at +6. Encode absent data fields as zero. Preserve reserved bytes as specified. Assert byte offsets and lengths in tests. Do not serialize compiler padding.

Use CRC-32/ISO-HDLC with reflected polynomial `0xEDB88320`, initial and final XOR `0xFFFFFFFF`, in ascending address order. The check value for ASCII `123456789` is `0xCBF43926`. This matches `zlib.crc32`. Exclude the CRC field entirely. The image stamper's zero-substitution rule is specific to firmware images. The existing hardware CRC technique can process all 255 data words after peripheral reset with the appropriate bit reversal and final complement.

### Boot selection and write order

Validate magic, supported format, CRC, preference, flags, presence and calibration constraints before using a page. Compare generations modulo 2³². A positive unsigned difference less than 2³¹ means newer. Treat a half-range difference as ambiguous.

| Main | Backup | Boot action |
| --- | --- | --- |
| Valid | Identical valid | Load main. Perform no flash write. |
| Valid | Invalid | Load main and repair backup from the exact validated image. |
| Invalid | Valid | Load backup and repair main from the exact validated image. |
| Valid | Valid, different generations | Load the newer page and repair the older one. |
| Valid | Valid, same generation but different payload, or ambiguous ordering | Proposed tie break is main for this boot. Report the conflict and retain both for inspection. |
| Invalid | Invalid | Try factory import below, otherwise use documented defaults. |

**Save.** Construct one complete new generation. Skip unchanged saves when both copies match. Erase the backup first, program data, program its CRC last, and verify by readback and full validation. Only then erase, program and verify main with the identical image. Use page erase and aligned programming, relock flash on every exit, and enforce the two allowed addresses in the driver. If backup is the only valid or newest copy, repair main before starting the next save. If that repair fails, cancel the save. A repair copies the same generation and touches only the target.

**Interruption.** During an update of an existing mirrored pair, the old main remains the recovery source until the new backup is valid. Once the new backup is valid it can win at boot even if the PC never saw a success response. If the second write fails, reload the newest valid copy into the committed state and report a degraded mirror. A failed repair must leave the source intact. Avoid repeated automatic retries on every loop.

**D10 — Flash timing.** Do not rely on flash-resident interrupts running throughout erase or programming. Schedule saves and erases only when logging and calibration capture are idle. Finish any in-flight LCD transaction, pause acquisition at a scan boundary, account for the gap, and return to a complete scan before acknowledging. A paused interval contributes no invented charge or repeated samples. Check elapsed time against a free-running timer if SysTick is delayed. Define the servo behavior during a pause with D4. If uninterrupted measurement is required, qualify an alternative using RAM execution and adequate DMA buffering before enabling live saves.

### Factory import and blank-device behavior

Read the first 60 bytes at `0x08003400` as a separate legacy format. It has no confirmed record CRC. Proposed validity checks are a nonblank record, matching board identity, completed stage `0x0055` at offset `0x38` and strictly increasing current sums within `0…262080`. Confirm the stage requirement on real records. The current application can accept a matching ID without testing the completed stage. Do not reject useful current data solely because old knob endpoints are absent.

- At `+0x30` compare four little-endian halfwords to the low 16 bits of the halfwords at `0x1FFFF7AC`, `0x1FFFF7B0`, `0x1FFFF7B4` and `0x1FFFF7B8` plus `0x53`, `0x57`, `0x56` and `0x56` respectively.
- The unsigned 32-bit values at `+0x00`, `+0x04` and `+0x0C` are sums of **64** conversions for zero, 5 A and 10 A. Convert each sum `S` to Q12.4 using `round(S / 4)`. Set the current zero flag and physical references 5,000 and 10,000 mA. Recheck ordering after rounding.
- The value at `+0x10` records voltage during a current calibration step. No corresponding known voltage reference was identified. Leave voltage calibration empty and use the nominal slope. Use the default small layout and independently learned knob endpoints.
- If both settings pages are invalid and factory import succeeds, initialize both mirrors backup-first on owned pages. If import fails, use a small layout, nominal voltage, and unavailable current as in D3. Leave missing current calibration visible and allow USB commissioning. Never initiate the old factory calibration workflow or rewrite page 13.

## 9. Implementation sequence and verification

### Resource limits

The reference application build with Arm GCC 10.3.1 uses **43,144 of 58,368 flash bytes**, leaving **15,224 bytes**. Static RAM is 732 bytes of initialized data plus 4,416 bytes of zero-initialized data. With 20,480 bytes of SRAM and the linker's 2,048-byte stack reserve, 13,284 bytes remain before additional allocations. These are baseline measurements. Measure again after each change.

| Proposed working storage | Bytes | Calculation |
| --- | ---: | --- |
| ADC double buffer | 20 | 2 scans × 5 halfwords |
| Voltage and current histories | 1,312 | 2 × 328 halfwords |
| Two RGB565 rows | 1,280 | 2 × 320 halfwords |
| Both plots' prepared vertical spans | 1,052 | 2 plots × 263 columns × 2 one-byte Y coordinates |
| Completed report queue budget | 384 | 8 records of up to 48 bytes |
| One shared page construction buffer | 1,024 | Reuse for writes and verification |
| **Named buffers** | **5,072** | Excludes filter state, control data, strings, alignment and stack |

These are gross sizes. Remove obsolete allocations such as the old 640-byte ADC window and duplicate 500-point histories when replacing those paths. Do not copy the new histories into every display snapshot. A full RGB565 screen would take 153,600 bytes. Keep buffers static, measure stack high-water use with simultaneous interrupts, and inspect the linker map for unexpected floating-point formatting or duplicated tables.

### Suggested work packages

The following paths refer to the current C application. The responsibilities and interfaces above also apply if implementing from scratch. Keep hardware-specific operations separate from arithmetic and protocol code so the latter can run on a host. Follow the project's top-down layout with guarded headers, public flow before private helpers and a single owner for each state object.

| Order | Work and likely files | Evidence required before integrating the next dependent feature |
| ---: | --- | --- |
| 1 | Define units, calibration conversion, settings codec and tests in `inc/wm_types.h`, `src/measurements.c` and `src/calibration.c`. Replace factory startup logic with a read-only importer. | Native tests cover numeric limits, optional points, fixture conversion and known CRC vectors without touching hardware. |
| 2 | Replace DMA window polling with completion interrupts in `src/middle/adc.c`. Rework `src/main.c` and `src/sys_utils.c` to separate timekeeping, acquisition and foreground services. | Instrument interrupts and counters. Demonstrate one processing pass per five conversions, independent charge integration and 40 Hz paired history. |
| 3 | Implement knob mapping and timer startup in `src/middle/ppm.c` and `src/init.c`. Remove the guard from measurement and screen state. | Scope measurements for first and subsequent pulses, endpoint learning and filter response, including bootloader handoff. |
| 4 | Add streaming and capture commands in `src/cli.c` with nonblocking transport in `src/middle/usb_cdc.c`. Size the Embedded CLI binding store, help output and command buffers for all commands. | Exercise real CLI framing on simulated endpoints, then capture both CSV formats on a PC. Verify `help` includes the last registered command. |
| 5 | Add the two-page backend in `src/middle/flash.c` and address constants in `inc/wm_hardware.h`. Integrate preview, save, cancel, destruction and boot repair. | Test simulated power cuts first. Confirm D1 before exercising physical erase. Verify both mirrors, rollback behavior and preserved factory bytes. |
| 6 | Add layout descriptors and the 5/10 Hz scheduler in `src/screen.c`. Implement scaled glyphs, plot spans and row transfers in `src/drawing.c`, `src/lcd.c` and `src/middle/spi.c`. | Compare both layouts with reference images. Verify panel timing, missed frames, and USB responsiveness under load. |
| 7 | Run integrated endurance, recovery and resource tests. Update operator instructions and protocol examples. | Record toolchain, firmware version, flash/RAM use, maximum ISR time, missed scans, dropped rows, timing observations and outstanding board-specific limitations. |

The display can be developed against synthetic history after step 1. Flash and USB work can use an in-memory configuration backend until the hardware migration decision is settled. Preserve the HID application boundary and image tests throughout.

### Acceptance cases

| Test | Expected result |
| --- | --- |
| Constant 12,000 mA for 100,000 scans at 105 µs | 10.5 s and 35 mAh. Changing the log period or blocking USB must leave the result unchanged. |
| Independent step and impulse on each ADC rank | Only the corresponding filter responds. The measurement CSV preserves unfiltered extrema even when the filtered history misses an impulse. ADC CSV remains in rank order. |
| 10 s aligned capture | 400 paired history writes and 100, 200 or 400 complete measurement rows at 100, 50 or 25 ms respectively. ADC mode yields 100 rows in a separate run. Exercise a tick wrap and a scan exactly on a window boundary. |
| Freeze drawing for 135 ms | Five or six history entries arrive depending on phase. The next render uses the latest data, with no stretching of plot time or backlog of stale frames. |
| Plot startup, ring wrap and layout change | Rightmost data is newest. Each of 320 slots contributes to one bin. Both traces use identical time boundaries. A peak raises only its own scale. Falling readings and layout changes do not lower it. |
| Screen edges and rate limits | Check full-width rules at Y = 100, 201, 225. Verify `160.0A`, `50.00V`, `99.9W`, `100W` and `8000W`, bar shrink to zero and missing glyphs. At most five numeric changes per second, ten animation opportunities per second. |
| Interrupted save, either page corrupted, both invalid, unsupported version | Recover the newest valid settings, repair only the intended mirror, preserve unknown contents per D1 and fall back to factory data when applicable. Test interruptions after erase, during payload and after CRC on both pages. |
| Calibration lifecycle | Capture zero and references, preview, cancel, save, restart, then destroy and restart on simulated flash. Verify the layout is independent of pending calibration and page 13 is byte-identical. |
| Slow host, USB disconnect and reconnect | No mixed rows, partial commands across sessions or resets from command prefixes. Confirm loss accounting, clean stop and recovery. |
| Combined hardware load | Run 25 ms logging, large changes on both plots, tone output and servo movement together. Verify no missed scans, correct charge, stable PWM framing, 10 Hz animation and adequate stack margin. |

For this repository, run `build.bat all test` on Windows or `make all test` with Arm GNU, Python 3 and a native C compiler. Extend `tests/test_meter.c` and `tests/test_cli.c` and add isolated tests for page recovery and rendering. The current tests cover the earlier application. Replace expectations that depend on the retired 21 ms sampling path, automatic factory writes or the startup guard. Use `build.bat size` for the stamped image and `arm-none-eabi-size build/wm150.elf` for static RAM. Keep simulation results separate from measurements made on the physical board.
