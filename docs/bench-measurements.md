# WM150 first-board measurements

For the latest calibration table, see [dual ADC calibration](#dual-adc-calibration) and the [loaded 50 kHz test](#loaded-50-khz-test). The [earlier defaults](#default-calibration) apply to sequential builds.

Bench session on 27 December 2026, one GD32F103CBT6 WM150. The meter was USB powered with the Black Magic Probe connected, servo unloaded and both settings pages erased. Unless otherwise stated the battery and load terminals were open. Open input is a useful operating condition but does not establish a precision zero at the terminals.

**Result.** Changing the TIMER2 trigger restored fast acquisition. Both 50 and 100 kHz sustained the requested throughput. The main remaining error is analog. Changing the voltage sampled immediately before current changes the current code, even with the output unloaded. A fixed zero cannot correct this across the input range.

**Board left running.** The 50 kHz application (`7BF5D369`, 67,224 bytes) and silent bootloader with screen (11,664 bytes) matched their binaries on final SWD readback. The loader region, intervening flash and both settings pages matched the pre-study backup. The meter restarted in the small layout and answered `version`, `calib_view`, `layout` and `start_log 25` on COM21.

## Normal metering

The initial application was v2.0, CRC32 `6E5DAF74`. Its current scale assumes 160 A at 4,095 counts, and its voltage scale assumes 19.875 V at 1,536 counts. Neither gain was factory calibrated. The knob was at the long-pulse end. No calibration or layout was saved.

| Run | Observation |
| --- | --- |
| 30 s at 25 ms with nominal curves | 1,201 rows, 1,200 exact 25 ms timestamp gaps. Mean 0.260 V and 3.762 A. Charge increased by 31.345 mAh and energy by 0.008 Wh. |
| 50 and 100 ms measurement CSV | 100 and 50 consecutive intervals respectively, all exact by device timestamp. |
| 100 ms diagnostic CSV | 101 filtered readings. PA3 3,264–3,265, PA4 20, PA6 96, PA7 207, PB0 1. |
| 30 s at 25 ms after temporary zeros at 20.375 and 96.8125 | 1,199 of 1,201 averages read 0.00 A, two read 0.01 A. Charge rose 0.005 mAh, equivalent to 0.6 mA over that interval. All voltage averages read 0.00 V. |

The meter integrates clamped instantaneous samples. CSV converts the average raw code. A zero-looking CSV row can still add charge. The charge endpoints have 0.001 mAh resolution. Repeat over longer periods before choosing a deadband.

### Repeatability

Six software resets with USB power maintained gave a first prompt 2.360–2.361 s after the reboot command. Each run collected four diagnostic rows, then one current and one voltage zero capture. Each capture averages 953 scans and rounds to 1/16 count. All changes were canceled.

| Boot | PA4 voltage zero | PA6 current zero |
| ---: | ---: | ---: |
| 1 | 18.875 | 95.0625 |
| 2 | 17.8125 | 93.9375 |
| 3 | 19.5 | 95.6875 |
| 4 | 17.8125 | 93.9375 |
| 5 | 17.8125 | 94 |
| 6 | 19.3125 | 95.5 |

The between-boot spread corresponds to about 22 mV and 68 mA on the nominal scales. PA6 minus PA4 varied only from 76.125 to 76.1875 counts in this series. That suggests a shared shift. It does not identify the cause. Within another single boot, five alternating small/large layout blocks of seven captures each gave block means spanning only 0.027 count on PA4 and 0.045 on PA6. There is little evidence that font choice accounts for the boot variation.

### Runtime checks

For controlled snapshots, scan SWD first, attach and detach, issue a CLI reboot, then acquire without halting. Reattach to the known target once at the end, read the counters and reset. Scanning an already running board during a measurement can interrupt DMA and trip the PWM fault latch.

| Layout | Full scans / elapsed since first scan | Frames queued / numeric updates | Missed deadlines / LCD errors / ADC faults |
| --- | ---: | ---: | ---: |
| Small, 30 s of 25 ms CSV | 315,015 / 33.076 s | 309 / 155 | 0 / 0 / 0 |
| Large, 15 s of 25 ms CSV | 172,183 / 18.079 s | 160 / 80 | 0 / 0 / 0 |

The scan counters include the splash. They agree with 9,524 five-channel scans/s within millisecond tick resolution. The display schedules about 10 frames and five numeric updates per second after the splash. This is a mostly static load. It does not measure worst-case drawing time. TIMER0 prescaler 71, reload 19,999 and compare 2,100 agree with the reported 2,100 µs command. No waveform was scoped.

## PC STREAM MODE

### Why the original build sent only a header

On CRC32 `6E5DAF74`, two independent `start_fast` attempts produced a valid acknowledgement and JSON, followed by zero payload bytes. In the longer attempt the debugger found 197 ADC faults after roughly three seconds. The configured sequence length was two, the DMA counter still held 60 halfwords, and the timer reload was 1,439.

With the core halted and the peripherals running, the TIMER2 counter advanced but update TRGO left the ADC status clear and DMA at 60. Selecting the internal CH0 PWM1 compare reference at count 720 produced alternating PA4 and PA6 samples and both DMA completion flags with CH0 pin output still disabled. This isolates the failing trigger path. It does not establish the electrical reason the update event was missed.

The fix selects `TIMER_TRI_OUT_SRC_O0CPRE` and a half-period compare. Both rate variants use the same code. No GPIO, host protocol or persistent format changes. Application updates used the `bootloader` command and HID v4 updater, which confirmed CRC and commit. The bootloader itself was left in place.

### Delivery

Read the header separately, time the binary payload with Python's monotonic performance counter on Windows, and check the top two bits of every payload byte against repeating 0, 1, 2, 3. Read the firmware's DMA producer and loss counters at the terminal halt. These counters are independent of PC reads but cannot count conversions that never reached DMA.

| Firmware | Host duration | Pairs saved | DMA pairs | Firmware drops / discards | Host rate |
| --- | ---: | ---: | ---: | ---: | ---: |
| 50 kHz, `7BF5D369` | 121.001 s | 6,050,265 | 6,050,820 | 0 / 0 | 50,001.56/s |
| 50 kHz, same build | 16.009 s | 800,475 | 800,475 | 0 / 0 | 50,001.72/s |
| 100 kHz, `8B53A5FE` | 45.009 s | 4,501,095 | 4,501,095 | 0 / 0 | 100,003.16/s |

All three runs had zero tag errors and zero reported ADC faults. In the first run the host ended on a 3,000-byte read boundary. The 555-pair difference fits inside one such read. Its exact location is unknown. For the repeats the reader switched to 60-byte reads for the last half second and the debugger held the CPU stopped for 250 ms before reset to let Windows drain completed data. Both repeats matched exactly. Rates use bytes and elapsed time **after** the first 60 bytes, excluding mode entry. The roughly 31 ppm difference from nominal is relative to this PC clock.

The experimental build is a transport test. The default 50 kHz application was reinstalled and used for the following two tests.

| Disturbance at 50 kHz | DMA pairs | Host pairs | Dropped | Discarded | Invalid tags |
| --- | ---: | ---: | ---: | ---: | ---: |
| Pause PC reads for one second | 300,525 | 254,070 | 46,455 | 0 | 0 |
| Send `reboot` and `start_adc`, close port for 0.5 s, reopen | 300,465 | 274,620 | 24,600 | 705 | 0 |

In the first case all losses were accounted for by firmware drops. After reconnect another 540 pairs were absent beyond the two counters, consistent with discarding in-flight or buffered data. Streaming resumed without another header and the MCU remained in fast mode. Valid tags do not prove continuous acquisition. If the receiver needs to identify and locate time gaps, add a sequence counter to the wire format.

### Analog baseline changes on mode switch

Each of these runs captured both zeros in meter mode immediately before `start_fast`. The JSON header contained the captured points. The table uses the mean of the entire raw payload and applies the advertised piecewise conversion to each sample before averaging.

| Pair rate | Header zero V / I (codes) | Mean raw V / I (codes) | Raw standard deviation V / I (codes) | Mean decoded V / I |
| --- | --- | --- | --- | --- |
| 50 kHz | 19.375 / 96.0625 | 10.300 / 101.840 | 0.493 / 0.445 | 0 V / 0.231 A |
| 100 kHz | 19.5625 / 96.25 | 23.941 / 110.058 | 0.430 / 0.411 | 0.057 V / 0.552 A |

At 50 kHz the voltage zero looks perfect only because conversion clips below zero. The raw voltage actually moved down by nine counts. The first pair was 2 / 93 in both runs. Allow for a startup transient when characterizing the steady state. Preserve the raw data for analysis.

Changing modes changes the preceding channel, sampling time, scan rate, ADC calibration and display/USB workload together. These measurements do not distinguish ADC loading, analog settling and reference changes. Measure several voltages and known currents in each mode before reusing meter calibration in the receiver. Avoid hard-coding any one board's offsets.

## Known DC voltage, no external load

The supply was connected at the WM150 input. The operator's voltmeter reading was **24.183 V**. It was a spot reading, not a synchronized reference trace.

| Acquisition | PA4 | PA6 | Nominal V | Nominal A |
| --- | ---: | ---: | ---: | ---: |
| First meter run, 81 rows at 25 ms | 1,869 | 100 | 24.175 | 3.872 |
| Meter immediately before fast run, 81 rows | 1,867 | 98 | 24.164 | 3.838 |
| 50 kHz fast stream, 500,505 pairs | 1,820.23 | 123.64 | 23.553 | 4.831 |

Meter ADC columns are rounded, filtered diagnostic readings taken just after each CSV run. The fast ADC columns are raw means. This fast capture had valid tags, but the debugger transcript failed to save, so only the host count is available for this trial.

The uncorrected meter was within 20 mV of the reference at this one voltage. Subtracting the open-terminal voltage as a fixed offset while retaining the nominal slope would have made that result worse. The fast-mode discrepancy was about −0.63 V (−2.6%). At 50 kHz, PA6 increased by about 22 counts from the open-terminal stream, equivalent to roughly 0.86 A on the nominal slope. There was no external load change to explain that as load current. A separate fast zero alone would leave this error.

The first 50 kHz pair at the applied voltage was 1,857 / 94. PA4 approached 1,820 in a few pairs while PA6 took many more samples to approach 124. A receiver should keep the raw startup samples identifiable. The steady bias persists long after the transition.

**USB VBUS test.** With 24 V connected and USB unplugged, the debug probe read about 3,269 counts on PA3, close to the USB-only reading of 3,262. PA3 stays high without USB and cannot reliably indicate VBUS presence.

PA3 moved from about 3,262 to 3,300 with the DC source connected. The [factory formula](../reverse-engineering/mfg-provided-fw-update-decompiled.c#L5976) converts those readings to roughly 4.78 and 4.83 V. This is compatible with a supply rail and inconsistent with directly tracking the 24 V input. It does not prove which rail. PA7 stayed near 204–209. Its function remains unresolved.

### Separating trigger rate from sample time

After starting the 50 kHz application, halt the CPU with ADC0, DMA0 and TIMER2 still clocked. Stop TIMER2, change the period, midpoint compare and sampling time, restart, wait at least 100 ms and stop it again. Read the last 30 pairs in the circular DMA buffer. Repeat in one boot without recalibrating the ADC between settings. These short snapshots isolate configuration effects. They are not USB throughput tests.

| Pairs/s | Acquisition cycles per input | PA4 mean | PA6 mean |
| ---: | ---: | ---: | ---: |
| 2,000 | 71.5 | 1,839.87 | 94.70 |
| 5,000 | 71.5 | 1,839.77 | 96.10 |
| 10,000 | 71.5 | 1,839.70 | 99.67 |
| 20,000 | 71.5 | 1,836.80 | 105.93 |
| 50,000 | 71.5 | 1,820.27 | 123.57 |
| 20,000 | 239.5 | 1,847.50 | 105.87 |
| 50,000 | 41.5 | 1,817.83 | 124.07 |
| 100,000 | 41.5 | 1,776.73 | 151.57 |

At 20 kHz, extending acquisition from 71.5 to 239.5 cycles recovered about 11 voltage counts while the current moved less than 0.1 count. At fixed 71.5 cycles, increasing from 2 to 50 kHz moved current by about 29 counts. Thus increasing acquisition time alone does not address both channels.

### Changing the preceding channel

With the supply and load unchanged, keep the second rank on PA6 and vary only the first channel. The timer, sampling time (71.5 cycles), second channel, and ADC calibration stay fixed within each comparison.

| First channel at 50 kHz | First rank mean | Second rank PA6 mean |
| --- | ---: | ---: |
| PB0, knob at low end | 0.03 | 102.20 |
| PA6, current repeated | 114.90 | 115.00 |
| PA4, normal fast voltage input | 1,820.53 | 124.00 |
| PA3, high auxiliary input | 2,849.53 | 139.27 |

Switching the preceding channel from PB0 to PA3 shifted current by 37 counts (about 1.45 A nominal). Returning to PA4 restored approximately 124. At 20 kHz, preceding PA4 with PA3 instead of PB0 changed the PA4 result from 1,831.57 to 1,875.23.

**Control after disconnecting the supply.** With PA4 still decaying, repeating the 50 kHz test gave 102.03 on PA6 after PA4, 102.20 after PB0, and 138.10 after PA3. The PB0-first reading was identical with and without 24 V. Only the PA4-first reading shifted by about 22 counts when the supply was removed. This isolates a dependence on which channel was sampled first. ADC input loading and charge transfer through the multiplexer are plausible mechanisms. These measurements do not establish the circuit impedances.

The [ADC sweep CSV](bench-adc.csv) includes all 72 snapshots in acquisition order within each run. Channels 3, 4, 6 and 8 are PA3, PA4, PA6 and PB0. Each mean and population standard deviation is in raw counts. Each run starts after a reboot. The disconnected runs have residual voltage and are not zero references.

## After removing the supply

The operator confirmed that the voltmeter and screen both decayed slowly. The supply was physically disconnected, USB power remained on and there was no external load. The 10 ms PA4 filter cannot explain this timescale. It is consistent with stored input charge, but the data cannot identify a capacitance or resistance independently.

![WM150 discharge trace](bench-discharge.svg)

The first diagnostic sample in the plot was already down to 335 counts (4.335 V nominal). The first sample at or below 154 counts was 68.92 s later. This is **additional time** after the 4.335 V reading. At 239.42 s the reading was still 39 counts (0.505 V). The 19.72 s interval between the two captures is left blank. The plot uses every fifth 100 ms reading. The voltmeter was not logged and its loading may have influenced the curve.

A least-squares fit to all 2,200 readings gave `code(t) ≈ 23.2 + 315.0 × exp(−t / 79.0 s)` with residual standard deviation 0.56 count. Treat 79 s as an empirical time constant for the observed low-voltage tail. Do not extrapolate it back to the instant of disconnection or treat the fitted floor as a calibration.

[Manual entry](../bootloader/README.md#manual-entry) tests the mean of 64 PA4 readings at reset. The nominal 2 V boundary is about 154.6 counts. Residual input voltage can therefore block manual entry after the battery or supply has been removed. The exact crossing may differ in the loader, which samples differently. Use the interactive `bootloader` command when available.

## Default calibration

These values remain the defaults for sequential builds. Dual ADC builds use the [29 December table](#dual-adc-calibration).

![Measured current response, deviations from the endpoint line and the zero shift with input voltage](bench-calibration.png)

The line through the unrounded 0 and 5 A means has a slope of 17.7425 counts/A. Relative to that line the 1 A mean is high by 5.24 mA and the 3 A mean is high by 1.58 mA. Both deviations fall within the scatter of repeated captures. The firmware uses a separate segment above 1 A, so its 3 A result differs from this straight-line comparison. The two voltage references alone cannot reveal voltage nonlinearity.

For the follow-up measurements the WM150 ran in five-channel meter mode with USB and the probe connected. The Atorch electronic load was on the output. Each CLI capture averages 953 new scans and rounds to 1/16 count. All captures were temporary and were canceled after each block. The firmware stores absolute ADC coordinates in sixteenths of a count.

With the supply removed and the WM150 input shorted, 12 captures averaged 18.391 on PA4 and 95.573 on PA6. The voltage zero rounds to 18.375. With the input powered and the load disabled, the voltmeter at the input read 24.182 V. PA4 averaged 1,867.8125 and PA6 averaged 99.819 over ten captures per channel after discarding two initial captures for settling. Use this powered, unloaded PA6 value as the current zero for the load tests. The two offsets differ by about four counts, so a single fixed current zero cannot match both conditions.

The operator reported approximately ±3 mA fluctuation on the Atorch at each constant-current setting. This describes readout stability only. There was no independent current reference. Each powered block below excludes the first two captures per channel. Average the retained PA6 captures at each level, then round to the nearest sixteenth, with ties rounded up.

| Atorch current | Retained captures | Mean PA6 | Stored ADC × 16 | Use |
| --- | ---: | ---: | ---: | --- |
| Off, before | 10 | 99.81875 | 1597 | Zero |
| 1 A | 30 | 117.65417 | 1882 | A |
| 3 A | 32 | 153.07422 | — | Check only |
| 5 A | 20 | 188.53125 | 3017 | B |
| Off, after | 12 | 99.73958 | — | Check only |

The [compiled defaults](../src/settings_store.c) also use PA4 codes 294 and 29885 in Q12.4 for 0 and 24,182 mV. Voltage B is empty. The current segments give 17.8125 and 17.734375 counts/A. The separate 3 A measurement rounds to Q12.4 code 2449 and converts to **2,998 mA**. The final no-load mean lies just below the initial zero and converts to 0 mA. Individual noisy samples can still accumulate charge.

The diagnostic PA7 reading also changed with load, roughly 208, 220, 246 and 270 counts at 0, 1, 3 and 5 A. It returned near 208 after unloading. The circuit function remains unknown.

These are starting values for other boards. Above 5 A the firmware extrapolates the A–B slope. Neither high-current accuracy nor fast-mode accuracy was verified by this test. `calib_curr_zero` changes the first segment because the other points are absolute. Use `calib_curr_zero_shift` to correct the offset at a chosen input voltage while retaining both measured slopes.

## Next measurement to prioritize

1. Repeat the [loaded 50 kHz test](#loaded-50-khz-test) across boots and at 20, 25 and 40 kHz. The receiver interpolates between 10 and 100 kHz.
2. Repeat no-load measurements at several stable input voltages and compare loaded readings to an independent current reference. The present tests cannot establish absolute current accuracy, polarity range or the physical amplifier gain.
3. For precision logging, measure the initial transient and long-duration drift at each rate. Do not assume calibration captured in five-channel mode transfers to either two-channel mode.

## Selectable dual ADC rates on 28 December 2026

The 67,888-byte v2.0 application (CRC32 `4396260D`) ran on the same USB-powered WM150 with the supply, load and PWM output disconnected. Each run started from a fresh boot. The PC sent the command over USB CDC, checked the JSON header and recorded the raw binary stream. SWD readback at the end of each run confirmed the selected rate, TIMER2 period, dual mode, PA4 and PA6 ranks and 71.5-cycle sampling windows. No debugger halts were used during the timed interval.

Each explicit rate had a 60-second timing window after one second of warm-up. A separate 10-second test of the bare command confirmed the 50 kHz default. The table uses host arrival times for throughput and counts four bytes per voltage/current pair. Payload excludes the handshake and USB overhead. DMA, PC, drop and queue totals cover the entire recording including warm-up and drain.

| Start command | Elapsed (s) | Timed pairs | Pairs/s | Payload (kB/s) | DMA pairs | PC pairs | Dropped | Queued | In USB copy |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `start_fast 10000` | 60.001227 | 600,030 | 10,000.30 | 40.001 | 610,155 | 610,155 | 0 | 0 | 0 |
| `start_fast 20000` | 60.000475 | 1,200,045 | 20,000.59 | 80.002 | 1,220,220 | 1,220,220 | 0 | 0 | 0 |
| `start_fast 25000` | 60.000570 | 1,500,060 | 25,000.76 | 100.003 | 1,525,335 | 1,525,320 | 0 | 0 | 15 |
| `start_fast 40000` | 60.000065 | 2,400,075 | 40,001.21 | 160.005 | 2,440,455 | 2,440,455 | 0 | 0 | 0 |
| `start_fast 50000` | 60.000055 | 3,000,090 | 50,001.45 | 200.006 | 3,050,625 | 3,050,625 | 0 | 0 | 0 |
| `start_fast 100000` | 60.000167 | 6,000,195 | 100,002.97 | 400.012 | 6,101,070 | 6,101,070 | 0 | 0 | 0 |
| `start_fast 25000` (repeat) | 60.000576 | 1,500,060 | 25,000.76 | 100.003 | 1,525,335 | 1,525,335 | 0 | 0 | 0 |
| `start_fast` | 10.000530 | 500,025 | 49,999.85 | 199.999 | 550,485 | 550,485 | 0 | 0 | 0 |

The first six runs delivered **14,947,845 pairs** (59,791,380 payload bytes) from 14,947,860 pairs produced. The largest absolute difference from nominal was 0.00305% relative to the PC clock.

The firmware recorded zero drops, discards or ADC faults. Every byte had the expected tag. PC totals plus any pairs queued or being copied at the terminal halt matched the DMA totals. These measurements verify delivery under the tested host conditions. They do not establish analog accuracy or guarantee uninterrupted operation with other readers or PC workloads.

On the first 25 kHz run the terminal halt occurred in the USB packet copy loop (`usbd_ep_data_write`, line 505 of `usbd_lld_core.c`). The producer had handed over 15 pairs (60 bytes) and the endpoint was still waiting to be marked valid. These pairs were outside the timing window. The repeat matched the producer count exactly.

Final SWD readback matched the new application. The bootloader and both settings pages matched the previous flash backup. After reset the meter answered `slow_sample` and produced four CSV rows at 25 ms spacing before returning to its prompt.

## Dual ADC calibration

On 29 December 2026 the first board received the following calibration. The [dual ADC build](../src/settings_store.c) uses it when neither saved settings nor valid factory current data are available. Factory current replaces the meter current curve and leaves both fast current curves empty. Saved settings always take priority, including cleared points.

The table gives absolute ADC counts. Multiply by 16 for the stored Q12.4 integers. The [50 kHz stream header](bench-dual-adc-50khz.json) contains the same points in receiver format.

| Reference | Meter | 10 kHz | 100 kHz |
| --- | ---: | ---: | ---: |
| Voltage zero | 18.8125 | 2.0625 | 20.375 |
| Voltage A, 24.186 V | 1867.6875 | 1864.8125 | 1848.4375 |
| Current zero at 24 V | 99 | 95.125 | 114 |
| Current A, 1 A | 116.6875 | 113 | 131.375 |
| Current B, 5 A | 187.4375 | 184 | 200.75 |

The WM150 had USB and the Black Magic Probe attached, with the servo output unloaded. Voltage zero used a shorted input with the supply disconnected. The voltmeter measured 24.186 V at the WM150 input with the Atorch DL24 off. Voltage B is empty. The small voltage drop under load gave useful checks but too little separation for a second gain segment.

Each live command averaged 953 meter scans, 1,000 pairs at 10 kHz and 10,000 pairs at 100 kHz. The fast captures each skipped 10 ms for settling. Repeated captures checked stability. The table uses the last successful captures at each reference. After the 5 A run, the DL24 was turned off and current zero was recorded again with 24 V applied. A final `calib_curr_zero_shift` with PWM active moved all three meter current points up by 0.3125 count to match normal operation. Both fast curves stayed unchanged.

### Load wiring and independent checks

**The DL24 USB cable affected the measurement.** With the WM150 connected to the same PC, removing the DL24 data cable increased mean meter current codes from 115.361 to 116.398 at 1 A and from 148.403 to 151.840 at 3 A. These differences correspond to about 59 and 194 mA. The input voltmeter reading held steady at each load. A parallel ground return could explain the change. The return path was not measured.

The loaded current points and 3 A check used the DL24 with its USB cable disconnected. Current references are CC setpoints. There was no independent ammeter. The normal current slopes are both 17.6875 counts/A. Accuracy above 5 A remains untested.

| DL24 setting | Input voltmeter | Meter voltage from recorded ADC | Difference |
| --- | ---: | ---: | ---: |
| 1 A | 24.166 V | 24.168 V | +2 mV |
| 3 A | 24.129 V | 24.129 V | 0 mV |
| 5 A | 24.092 V | 24.089 V | −3 mV |

The 3 A point was excluded from the fit. Applying the saved curves to the recorded ADC values gives the following results. The fast values come from the calibration sampler, with nine captures at each rate. The meter value is the median of 17 settled one-second readings with PWM active.

| Mode | ADC counts | Calculated current |
| --- | ---: | ---: |
| Meter | 152.125 | 3.004 A |
| 10 kHz | 148.4653 | 2.998 A |
| 100 kHz | 166.0764 | 3.001 A |

### Persistence and live streaming

`calib_save` wrote generation 1 of settings format 2. Both 1 KiB pages matched byte for byte with CRC32 `1F0E920C` over the first 1,020 bytes. The same pages survived the HID update to v2.1, dual ADC, 50 kHz default (68,260 bytes, application CRC32 `54E34447`). Final SWD readback matched the application binary and confirmed that flash below `0x08009000` was unchanged. After reset, `calib_view` reported both copies valid and `current_source=saved`. Three one-second meter readings were 24.177–24.178 V and 0 mA.

With the 24 V supply connected and DL24 off, each v2.1 stream ran from a fresh boot. The [receiver](../tools/usb_stream_rx.py) selected `fast` for both channels. Each row averages the converted samples over three seconds after a one-second warm-up. It clamps negative readings to zero before averaging. There was no concurrent voltmeter reading.

| Rate | Timed pairs | Mean V | Mean mA |
| ---: | ---: | ---: | ---: |
| 10 kHz | 30,015 | 24.180 | 4.1 |
| 20 kHz | 60,015 | 24.201 | 3.1 |
| 25 kHz | 75,015 | 24.199 | 40.7 |
| 40 kHz | 120,015 | 24.231 | 10.7 |
| 50 kHz | 150,015 | 24.205 | 18.3 |
| 100 kHz | 300,015 | 24.176 | 0.9 |
| 100 kHz repeat | 300,015 | 24.173 | 2.0 |

There were no bad tags, firmware drops, discards or ADC faults. The first 100 kHz halt caught `wm_fast_push` encoding 15 pairs after incrementing the total and before publishing them. The repeat accounted for 400,995 received and 15 queued out of 401,010 produced, including warm-up and drain.

No-load readings vary across boots. Before installing the compiled defaults, identical saved points gave 41.7, 8.4 and 2.5 mA at 10, 50 and 100 kHz respectively. At the measured gain, one ADC count is about 57 mA.

## Loaded 50 kHz test

On 29 December 2026, one continuous `start_fast 50000` run checked the saved 10 and 100 kHz curves at an intermediate rate. SWD readback matched the installed v2.1 dual ADC image (CRC32 `54E34447`) and both saved settings pages from the calibration session. This image predates the servo resume fix. The WM150 was connected to USB and the Black Magic Probe. The servo output was unloaded. The DL24 ran in constant-current mode with its USB cable disconnected.

The [receiver](../tools/usb_stream_rx.py) selected `fast` for both channels from the [stream header](bench-dual-adc-50khz.json). Each row averages 250,000 individually converted pairs over five seconds, allowing about ten seconds for settling after each change. Times are nominal seconds from the first pair, with the end excluded. The voltmeter was across the WM150 input. Current differences use DL24 settings, consistent with its front panel (about ±3 mA fluctuation at 1 A). There was no independent ammeter.

| DL24 | Window (s) | PA4 counts | PA6 counts | Voltmeter | Mean V | Δ mV | Mean A | Δ mA |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Off | 10–15 | 1858.563 | 103.343 | 24.187 | 24.1995 | +12.5 | 0.0101 | +10.1 |
| 1 A | 81–86 | 1856.984 | 120.991 | 24.168 | 24.1788 | +10.8 | 0.9901 | −9.9 |
| 3 A | 138–143 | 1853.995 | 156.109 | 24.131 | 24.1397 | +8.7 | 2.9888 | −11.2 |
| 5 A | 166–171 | 1850.988 | 191.337 | 24.094 | 24.1003 | +6.3 | 4.9939 | −6.1 |
| Off again | 208–213 | 1859.125 | 103.258 | — | 24.2068 | — | 0.0080 | +8.0 |

**Gain and offset.** From the initial zero to 5 A, PA6 rose by 87.994 counts. Interpolation predicted 87.931 counts, a difference of +0.072% relative to the predicted span. At 3 A, a point excluded from the fit, the reading was 11.2 mA low. The loaded readings support keeping the saved curves at 50 kHz on this unit. The result covers one boot and loads up to 5 A.

The interpolated current zero was 103.514 counts. Extending the first segment below zero gives −9.7 mA before loading and −14.5 mA afterward. The receiver clamps each negative sample to zero before averaging, which explains the positive unloaded means. Subtracting those means from the loaded readings would increase the error.

**Delivery and recovery.** The PC timed 10,668,795 pairs in 213.369466 s, or 50,001.51 pairs/s. Including warm-up and drain, all 10,719,285 produced pairs arrived. There were zero queue drops, discards, ADC faults, invalid tags or partial pairs. The debugger stayed detached throughout the timed capture. After reboot, both settings copies remained valid, `slow_sample` returned 24.186 V and 0 mA, and `start_log` produced 12 consecutive rows at 100 ms intervals. `end_log` restored the prompt.

### Transient during the 5 A load

At pair 8,052,442 (zero-based, nominal 161.04884 s), PA4 fell from about 24.1 V to a minimum of 35 counts (0.325 V) within 180 µs. It recovered to a sustained 23.5 V or higher after 5.8 ms. PA6 indicated 2.13 A at the trough in current and peaked at 6.97 A during recovery. The peak extrapolates beyond the 5 A calibration point. All 289 samples below 23.5 V occurred during this event, outside the steady 5 A window. Neither channel had an independent high-speed reference, so the cause is unknown.

![WM150 voltage dip and current recovery at 50 kHz](bench-50khz-transient.png)

The [raw ADC samples](bench-50khz-transient.csv) cover 1 ms before and 11 ms after the first sample below 23.5 V. Each row is one simultaneous pair, spaced 20 µs apart.
