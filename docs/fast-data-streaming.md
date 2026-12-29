# WM150 PC STREAM MODE

## Performance specifications

Use `start_fast` for the firmware default, normally **50,000 voltage/current pairs per second**. To select a rate on entry, supply one integer in Hz. For example, `start_fast 40000` samples each channel 40,000 times per second. The six choices work in both sequential and dual ADC builds. Reset the MCU before choosing another rate.

| Command | Pair interval | TIMER2 ticks | Payload bytes/s | Raw MB/min | Empty queue capacity | Time per 15 pairs |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `start_fast 10000` | 100 µs | 7,200 | 40,000 | 2.4 | 48 ms | 1,500 µs |
| `start_fast 20000` | 50 µs | 3,600 | 80,000 | 4.8 | 24 ms | 750 µs |
| `start_fast 25000` | 40 µs | 2,880 | 100,000 | 6 | 19.2 ms | 600 µs |
| `start_fast 40000` | 25 µs | 1,800 | 160,000 | 9.6 | 12 ms | 375 µs |
| `start_fast 50000` | 20 µs | 1,440 | 200,000 | 12 | 9.6 ms | 300 µs |
| `start_fast 100000` | 10 µs | 720 | 400,000 | 24 | 4.8 ms | 150 µs |
| Experimental 200 kHz build, bare `start_fast` only | 5 µs | 360 | 800,000 | 48 | 2.4 ms | 75 µs |

All builds use USB full-speed CDC ACM with a 64-byte bulk endpoint limit. Each pair contains two unsigned 12-bit codes (0–4095), packed into four bytes. The queue holds 480 pairs (1,920 bytes). No averaging, low-pass filtering, calibration or decimation is applied.

Read both `rate_hz` and `current_delay_ns` from the JSON header. Standard and release builds sample PA4 voltage on ADC0 and PA6 current on ADC1 simultaneously, with zero reported delay. The optional sequential build samples both on ADC0. Current then follows voltage by 7 µs through 50 kHz, or 4.5 µs at 100 kHz. Normal metering and CSV keep their five-channel ADC0 scan.

**Accuracy warning.** With 24.183 V applied and no load, the sequential 100 kHz readings correspond to about **22.99 V and 2.91 A** using the first board's meter calibration. Both sequential and dual ADC measurements showed rate-dependent bias. See the [measurements and dual ADC experiment](#fast-mode-accuracy-and-dual-adc-sampling).

**Before starting, check the servo output.** The meter repeats the last commanded PA8 pulse every 20 ms, including a manual `pwm` override, and ignores the knob until MCU reset. A faulted output stays off. Closing the port does not release the hold. There is **no stop command**.

## Firmware builds

From the repository root run `build.bat -j4 all test` with the options below. The paths assume unchanged defaults in [wm_config.h](../inc/wm_config.h). Use the matching options with `python -B tools/check_release.py` after building the bootloader and its native tests.

| Sampling and bare `start_fast` default | Build options | HID image | Release check options |
| --- | --- | --- | --- |
| Dual 50 kHz (standard) | None | `build/wm150.bin` | None |
| Dual 100 kHz | `WM_FAST_100KHZ=1` | `build/100khz/wm150.bin` | `--100khz` |
| Dual 200 kHz | `WM_FAST_200KHZ=1` | `build/dual/200khz/wm150.bin` | `--200khz` |
| Sequential 50 kHz | `WM_FAST_DUAL_ADC=0` | `build/sequential/wm150.bin` | `--sequential` |
| Sequential 100 kHz | `WM_FAST_DUAL_ADC=0 WM_FAST_100KHZ=1` | `build/sequential/100khz/wm150.bin` | `--sequential --100khz` |

Explicit `WM_FAST_DUAL_ADC=1` builds still use `build/dual/` and the `--dual` check option. Switching builds preserves saved settings. When switching from sequential to dual, repeat the [live calibration](../cli-guide.md#calibration) for both channels. The receiver uses the meter curve while matching fast points are unavailable.

The rate switches set the default for `start_fast` without an argument. Set at most one. The experimental 200 kHz option enables dual ADC automatically. Every image rejects `start_fast 200000` and other values outside the six selectable rates. To install an experimental image through the HID loader, pass the exact image path to `flash.bat`. Running it without a path builds and flashes the default image.

## Desktop receiver

Run [usb_stream_rx.py](../tools/usb_stream_rx.py) from the repository root. Install the dependencies once with `python -m pip install numpy PySide6 pyserial`. Fake mode only needs NumPy and PySide6.

| Command | Action |
| --- | --- |
| `python tools/usb_stream_rx.py --fake` | Display a simulated pulsed load with no serial access. The unlogged demo opens with ten seconds of history. |
| `python tools/usb_stream_rx.py` | Detect a single CDC port matching `28E9:018A`, open it and send `start_fast` at the console prompt. |
| `python tools/usb_stream_rx.py COM5` | Use an explicit port. `--port COM5` also works. |
| `python tools/usb_stream_rx.py COM5 --sample-rate 40000` | Request 40 kHz when starting a new stream. |
| `python tools/usb_stream_rx.py COM5 --log run.csv` | Record every decoded pair with calibrated values, raw codes and relative sample times. |
| `python tools/usb_stream_rx.py --log run.bin` | Autodetect and save the original binary payload. |
| `python tools/usb_stream_rx.py COM5 --attach run.bin.json` | Join an active stream with its saved header. Use only metadata from the same run. |

Use the **v2.1 tools and firmware together**. Both PC tools require the calibration block in the new header. Earlier tools can fail after the meter has entered fast mode. Reset the meter before restarting a failed handshake.

Use a fresh interactive console for a new capture. Omit `--sample-rate` to send the bare command. An explicit request must match `rate_hz` in the reply. The option is unavailable with `--attach` or `--fake`. Stop any CSV stream first and close other terminals. If several ports match, specify the one to use. The receiver does not probe unrelated ports. The **Stop** button closes the PC reader and finishes the log. It leaves the meter in fast mode with PWM held.

The plot shows voltage on the left in yellow and current on the right in blue. Each label identifies the [calibration source](#optional-conversion-to-engineering-units) used for both the plot and the CSV log (`fast`, `meter` or `nominal`). Both Y axes autoscale independently. The default window follows the last ten seconds. The receiver keeps up to 60 seconds of full-rate data in RAM. For wide views it draws the minimum and maximum in each horizontal group of samples in time order. Move the pointer over a trace to inspect the original sample pair.

| Control | Action |
| --- | --- |
| Pause view / Space | Freeze the displayed history. USB acquisition and logging continue. Resume live to catch up. |
| Mouse wheel / left drag | Pause the view and zoom at the pointer or pan through history. |
| + / − | Change the time span. During live capture the right edge follows the latest data. |
| Reset 10 s / Home / double-click | Restore the ten-second view at the newest data. |
| Save image / Ctrl+S | Save the current plot as a PNG. Works after stopping. |

`--log` also works in fake and attach modes. Choose a new filename. The receiver creates a sibling file with `.json` appended for the stream header. A `.bin` suffix selects binary recording. Other filenames select CSV, with columns `voltage_time_s,voltage_V,current_time_s,current_A,voltage_raw,current_raw`. Times start at the first decoded voltage sample and include the header's current delay. They assume continuous acquisition. Discarded bytes in the status bar indicate tag recovery. Whole-pair losses cannot be detected from the tags.

## Open the port

1. Select the application's CDC ACM port, for example `COM5` or `/dev/ttyACM0`. The current USB ID is `28E9:018A` and the product string is `GD32-CDC_ACM`. Other devices can share this example ID. Allow manual port selection. The HID bootloader is a separate device.
2. Open the port for binary reads and writes. Use 115200 baud, 8 data bits, no parity, one stop bit. Disable XON/XOFF, RTS/CTS, DSR/DTR flow control, local echo and all text or newline conversions. Assert DTR and leave it asserted. The baud setting is nominal. Data travels over USB bulk transfers with no UART baud-rate limit.
3. Choose **start** for a fresh console or **attach** for a meter already displaying `PC STREAM MODE`. On a fresh boot the console becomes ready after the two-second splash. An already streaming device can send binary data immediately.

If using a USB library directly, the CDC control interface is 0 and the data interface is 1. Write commands to bulk OUT `0x02` and read data from bulk IN `0x81`. Interrupt IN `0x83` is the CDC notification endpoint. A normal serial-port application leaves all endpoint handling to the OS.

## Start and switch to binary

### From an interactive console

Wait for the two prompt bytes `> ` (hex `3E 20`, no newline). Finish any outstanding calibration capture or flash save first. If needed, query `version` and `calib_view` now and read through the next prompt after each command.

If the host discarded the initial prompt when opening the port, send an empty CR on a known idle console and wait for a new prompt. A CR will execute a pending partial command, so do this only when the input line is empty. When integrating with an existing terminal, reuse its ready state if it already consumed the prompt.

Send `start_fast` or a [command with an explicit rate](#performance-specifications) in ASCII. Use one CR, LF or CRLF terminator. The interactive echo includes any argument. This example uses the default rate and CR. Escapes in the transcript represent actual bytes.

| Direction | Bytes | Meaning |
| --- | --- | --- |
| Meter → PC | `> ` | Ready |
| PC → meter | `start_fast\r` | Hex `73 74 61 72 74 5F 66 61 73 74 0D` |
| Meter → PC | `start_fast\r\n` | Interactive echo |
| Meter → PC | `OK\r\n` | Hex `4F 4B 0D 0A`, command accepted |
| Meter → PC | `{...}\n` | JSON header ending with one LF |
| Meter → PC | `3C 6A A3 C4 …` | Example binary bytes in hex |

An interactive `ERR …\r\n` means entry failed. Surface the error and wait for the prompt. On success switch the parser **immediately after the LF of the JSON header**. Preserve every following byte, including bytes already in the same read. Never flush the input buffer at this boundary. Do not expect another prompt, a length or an initial timestamp.

The acknowledgement means the command was accepted. The meter freezes PWM, stops normal measurement processing, draws `PC STREAM MODE` and switches from five ADC channels to two. Allow a delay before the first pair. Timing the first sample from the command or acknowledgement is unreliable. The receiver must be ready to read continuously even if the acknowledgement itself was delayed.

### From measurement or ADC CSV

Send the same command after consuming the previous stream's start acknowledgement. CSV mode suppresses echo. Finish parsing any pending CSV lines, including a line split across reads, until a complete line equals `OK\r\n`. The meter discards the unfinished measurement window. Read the same JSON line as in interactive mode, then decode binary. A malformed command during CSV can be silently ignored, so bound the handshake wait.

### Stream header

Read one ASCII JSON line through **exactly one LF**. Both tools allow five seconds to receive this line with no fixed byte limit. The next byte belongs to the binary stream. This example has a fast current calibration and explicitly cleared voltage points. For a complete example see the [50 kHz header captured on the first board](bench-dual-adc-50khz.json).

```json
{"format":"wm150-v1","firmware":"v2.1","rate_hz":50000,"current_delay_ns":0,"adc_bits":12,"bytes_per_pair":4,"tags":["V_lo6","V_hi6","I_lo6","I_hi6"],"voltage_mV":{"source":"nominal","points":[[0,0],[1536,19875]]},"current_mA":{"source":"measured","points":[[4,0],[104,4000]]},"calibration":{"rates_hz":[10000,100000],"slow_scan_us":105,"unsaved":false,"dual":true,"fast_dual":true,"voltage_mV":{"slow":[null,null,null],"low":[null,null,null],"high":[null,null,null]},"current_mA":{"slow":[[4,0],[104,4000],null],"low":[[8.5,0],[107.5,4000],null],"high":[[17.5,0],[125.5,4000],null]}}}
```

- Check `format` for `wm150-v1`, allow unknown fields and parse by key. `firmware` identifies the application version.
- `rate_hz` is the nominal number of **pairs** per second. Multiply by `bytes_per_pair` for payload bytes/s. `current_delay_ns` gives the current sample offset from voltage in nanoseconds. A value of **zero** means simultaneous sampling. A bare command on the experimental 200 kHz build reports `"rate_hz":200000,"current_delay_ns":0`.
- `adc_bits` gives the unsigned sample width. The `tags` array maps tag values 0 through 3 to the low and high six bits of voltage and current in transmission order.
- Top-level `voltage_mV` and `current_mA` carry the working meter curves, including unsaved edits. These provide the [fallback](#optional-conversion-to-engineering-units) when a channel has incomplete or incompatible fast points. The `calibration` object is required even when all fast points are empty.
- `calibration` adds the individual working points for each channel. The `slow`, `low` and `high` arrays cover the five-channel scan and the two fast rates in `rates_hz` order. Each has three fixed slots for zero, A and B. A missing point is `null`. A measured zero can be `[0,0]`.
- `slow_scan_us` is the period of a normal five-rank scan. `unsaved` means the working calibration differs from the committed settings. Both the meter and fast data in the header include pending edits.
- `dual` describes the running firmware and `fast_dual` describes the fast calibration. True means simultaneous dual ADC sampling and false means sequential sampling. Ignore `fast_dual` when all fast slots are empty.

Store the complete header alongside raw data. The meter sends it only on initial entry.

Keep reads binary even during setup. Consume exactly one LF after the JSON object. A second consecutive LF is a valid first voltage byte. Avoid text wrappers that read ahead into the payload.

### Attach, disconnect and exit

| Situation | Receiver action |
| --- | --- |
| Meter already streaming | Open the port, assert DTR and start the binary decoder with empty state. Expect no echo, greeting, header or new `OK`. Reuse metadata from the same run or record raw codes only. |
| USB session lost during entry | The acknowledgement or header may be lost. If the display shows `PC STREAM MODE`, attach directly. A second `start_fast` receives no reply. |
| USB reset, suspend, reconfiguration or detected port close | End the current capture segment. Discard any incomplete pair. On reconnect, reassert DTR and begin a new segment. The device discards stale queued data on detected session changes. |
| Receive-only client after DTR dropped | Raise DTR. If unavailable, a bulk OUT byte can reopen a known fast session, or re-enumerate USB. Incoming application bytes are ignored in fast mode. |
| User stops recording | Stop the reader and close the file and port locally. There is no trailer, summary, end marker or command to send. |
| Return to normal operation | Reset the MCU or remove **all** power. A connected battery can keep the meter running after USB is unplugged. After reboot the knob controls PWM again. |

The device ignores all application commands after accepting `start_fast`, even bytes following the terminator in the same write. This includes `reboot`, `pwm`, `end_fast` and all other stream commands. USB control requests still work. If the MCU rebooted during a disconnect, expect a fresh console and explicitly start a new capture.

## Wire format

Each completed scan produces exactly four bytes in this order. Bits 7–6 are the tag. Bits 5–0 hold six sample bits. The low six bits of each channel arrive first.

| Offset | Tag | Byte range (hex) | Data bits |
| ---: | --- | --- | --- |
| 0 | `00` | `00–3F` | Voltage bits 5–0 |
| 1 | `01` | `40–7F` | Voltage bits 11–6 |
| 2 | `10` | `80–BF` | Current bits 5–0 |
| 3 | `11` | `C0–FF` | Current bits 11–6 |

Use unsigned bytes. After checking the tags, reconstruct the two codes with

```text
voltage = (b0 & 0x3F) | ((b1 & 0x3F) << 6)
current = (b2 & 0x3F) | ((b3 & 0x3F) << 6)
```

All 256 byte values can occur, including NUL, CR, LF, XON and XOFF. Never split the binary stream on a character, search it for text, or interpret it as consecutive 16-bit words. A read can contain part of a pair, many pairs or no bytes at all.

### Alignment and recovery

1. Start expecting tag 0. For every byte compute `tag = byte >> 6`.
2. If the tag matches, retain its six low bits and advance to the next tag. Publish a pair only after receiving tags 0, 1, 2, 3 in sequence. Then expect 0 again.
3. On mismatch, discard the incomplete pair. **Reuse the mismatching byte immediately if its tag is 0**. Otherwise skip it and keep looking for 0.
4. Keep partial state across reads and ordinary read timeouts. Clear it on a known transport discontinuity, reconnect or capture end.

Tags recover alignment. They cannot detect a missing whole pair, a duplicated whole pair or altered data bits with intact tags. A gap can even splice fragments into a valid-looking pair. There is no application checksum, sequence number, timestamp or drop report. A mismatch count is a parser diagnostic, never a count of lost samples.

### Test vectors

| Wire bytes (hex) | Voltage | Current | Check |
| --- | ---: | ---: | --- |
| `00 40 80 C0` | 0 | 0 | Both zero |
| `3C 6A A3 C4` | 2748 | 291 | `0xABC`, `0x123` |
| `3F 7F BF FF` | 4095 | 4095 | Both full scale |
| `0D 40 80 C0 0A 40 80 C0` | 13, 10 | 0, 0 | Two pairs containing CR and LF |
| `6A A3 C4 00 40 80 C0` | 0 | 0 | Attach in the middle of a pair |
| `3C 6A A3 00 40 80 C0` | 0 | 0 | Missing tag 3, reuse the next tag 0 |

## Timing and backpressure

For a continuous segment, choose the first decoded voltage sample as time zero. For zero-based 64-bit pair index `n`, use `tV = n / rate_hz` and `tI = tV + current_delay_ns / 1e9` in seconds. For example, both samples in pair 1 occur at 25 µs with dual ADC sampling at 40 kHz. These estimates exclude gaps and clock error.

Each DMA half holds 15 pairs and supplies one 60-byte USB write. The device discards an incomplete half on an ADC fault and skips the block spanning a USB session change. USB packet boundaries have no protocol meaning. Several transfers can arrive in one OS read. A receiver limited to one 60-byte batch per millisecond will fall behind above 15 kHz.

When the ring fills, the device retains queued pairs and drops **new blocks of 15 pairs** until space opens. An ordinary stall can therefore deliver old buffered data followed by a gap. The queue capacity excludes USB and host buffers and provides no guaranteed scheduling margin. ADC faults can also interrupt the stream. Firmware retries acquisition at the selected rate without sending a status message or another acknowledgement.

Use a dedicated reader and drain chunks into a bounded queue or buffered file. Keep plotting, conversion and console output off the read path. Log host monotonic arrival times, byte counts, decoder resynchronizations and any host queue overflows separately. A host timestamp measures delivery time. It cannot reconstruct acquisition times through a stall. Mark suspect intervals and start a new time origin after known gaps.

## Long-run sample count

Install pySerial with `python -m pip install pyserial`. From the repository root, run [fast_stream_test.py](../tools/fast_stream_test.py) with the port. The first command selects 40 kHz at startup. The second joins that running stream for another count.

```powershell
python tools/fast_stream_test.py COM5 --seconds 600 --sample-rate 40000
python tools/fast_stream_test.py COM5 --seconds 600 --attach --rate 40000
```

Omit `--sample-rate` for the firmware default. If the display already says `PC STREAM MODE`, use `--attach` without `--sample-rate`. The tool discards one second of warm-up, then counts complete tagged pairs over the actual elapsed host time. It reports the observed rate, difference from nominal and unexpected tags. It does not save the payload. `--rate` overrides the comparison rate. On attach it is needed only for a nominal comparison.

In exactly 600 seconds expect `600 × rate_hz` pairs. At 40 kHz this gives **24,000,000 pairs**. Each pair counts as one sample per channel. Use the printed elapsed time for the comparison because the final read can run past the deadline. Repeat with a longer duration if the rate is low. Buffering at the start and end and differences between the PC and meter clocks affect the result. A steady shortfall can reveal throughput problems even with zero tag errors. Counting alone cannot prove continuity or analog accuracy.

## Reference receiver in Python

Save the following block as `receive.py`. Install pySerial with `python -m pip install pyserial`. Run `python receive.py COM5 capture.bin` for a fresh console with the prompt pending, or `python receive.py COM5 segment2.bin --attach` for an existing binary session. The example uses the bare command to select the firmware default. To request 40 kHz, change `command` below to `b"start_fast 40000"`. Use exclusive access and a fresh output path. Use Ctrl+C to stop local recording.

A fresh start saves the header in a separate `capture.bin.json` file. The binary file contains the original payload bytes, including any partial pair at either edge. The decoder yields only complete pairs. The fresh-start path reads exactly the prompt and echoed response so that binary bytes stay queued. For a GUI, expose start and attach as separate actions.

```python
import argparse
import json
import time


class Decoder:
    def __init__(self):
        self.parts = []
        self.mismatches = 0

    def feed(self, chunk):
        for byte in chunk:
            tag = byte >> 6
            if tag != len(self.parts):
                self.mismatches += 1
                self.parts.clear()
                if tag != 0:
                    continue
            self.parts.append(byte & 63)
            if len(self.parts) == 4:
                a, b, c, d = self.parts
                self.parts.clear()
                yield a | (b << 6), c | (d << 6)


def expect(port, expected, seconds=5):
    deadline = time.monotonic() + seconds
    seen = bytearray()
    while len(seen) < len(expected):
        if time.monotonic() >= deadline:
            raise TimeoutError(f"Expected {expected!r}, received {bytes(seen)!r}")
        seen.extend(port.read(len(expected) - len(seen)))
        if not expected.startswith(seen):
            raise ValueError(f"Unexpected response {bytes(seen)!r}. Check meter mode.")


def record(port, output, attach):
    port.dtr = True
    if not attach:
        expect(port, b"> ")
        command = b"start_fast"
        port.write(command + b"\r")
        expect(port, command + b"\r\nOK\r\n")

        line = bytearray()
        deadline = time.monotonic() + 5
        while not line.endswith(b"\n"):
            if time.monotonic() >= deadline:
                raise TimeoutError("Incomplete stream header")
            line.extend(port.read(1))
        header = json.loads(line.decode("ascii"))
        if header.get("format") != "wm150-v1" or not isinstance(header.get("calibration"), dict):
            raise ValueError("Expected a WM150 v2.1 stream header with calibration")
        requested = command.partition(b" ")[2]
        if requested and header["rate_hz"] != int(requested):
            raise ValueError("Unexpected sample rate")
        with open(output.name + ".json", "xb") as metadata:
            metadata.write(line)
        print(header["rate_hz"], "pairs/s")

    decoder = Decoder()
    pairs = 0
    last_pair = time.monotonic()
    try:
        while True:
            chunk = port.read(1024)
            if chunk:
                output.write(chunk)
                count = sum(1 for _ in decoder.feed(chunk))
                pairs += count
                if count:
                    last_pair = time.monotonic()
            if time.monotonic() - last_pair > 5:
                raise TimeoutError("No complete pair for 5 s. Check USB and meter mode.")
    except KeyboardInterrupt:
        pass
    finally:
        print(f"{pairs} pairs, {decoder.mismatches} unexpected tags")


if __name__ == "__main__":
    import serial

    parser = argparse.ArgumentParser()
    parser.add_argument("port")
    parser.add_argument("output")
    parser.add_argument("--attach", action="store_true")
    args = parser.parse_args()
    with open(args.output, "xb") as output:
        with serial.Serial(args.port, 115200, timeout=0.02, write_timeout=1,
                           xonxoff=False, rtscts=False, dsrdtr=False) as port:
            record(port, output, args.attach)
```

The five-second timeouts are receiver policy. Silence never signals a clean end. For offline decoding, create one `Decoder` per capture segment and iterate over `decoder.feed(chunk)` for each successive block of file bytes.

## Optional conversion to engineering units

**Check zero and gain at the selected rate.** Interpolation assumes linear changes with frequency. The standard build uses 71.5 sampling cycles throughout 10–100 kHz. Sequential builds change the sampling window at 100 kHz, which can bias intermediate estimates. The [first-board tests](bench-measurements.md#persistence-and-live-streaming) cover no-load readings at every selectable dual ADC rate. In the [loaded 50 kHz run](bench-measurements.md#loaded-50-khz-test), mean current was 6–11 mA below the DL24 settings at 1, 3 and 5 A. The DL24 provided the only current reference. Loaded interpolation at 20, 25 and 40 kHz remains untested.

Use `[ADC counts, physical value]` coordinates in mV or mA. Preserve fractional counts. Choose one curve per channel at startup, as in [`fast_points`](../tools/usb_stream_rx.py).

1. Start with the channel's top-level `points`. The receiver labels a `measured` source as `meter` and a `nominal` slope as `nominal`. A nominal curve can include a measured zero and a slope anchor above 4095 counts. Keep this fallback if any check below fails.
2. Require `calibration`, `rates_hz` equal to `[10000,100000]`, matching booleans `dual` and `fast_dual`, and `rate_hz` within that inclusive range. The experimental 200 kHz stream always uses the fallback.
3. Require a zero and at least one reference at both rates. Skip A or B only if both slots are null. The physical value in each pair must agree. At each rate require strictly increasing ADC codes in `[0,4095)` and strictly increasing unsigned 32-bit values starting at zero. Never combine fast points with independently editable `slow` points.
4. For each remaining slot, keep its physical value and compute `adc = low_adc + (high_adc - low_adc) * (rate_hz - 10000) / 90000`. Use these points as the `fast` curve. The example header gives current points `[[12.5,0],[115.5,4000]]` at 50 kHz and retains nominal voltage.

Return zero below the first point. Between points use linear interpolation. Above the last point extrapolate along the final segment. For example, `[[100.5,0],[1100,5000],[1600,10000]]` maps current code 1350 to 7.5 A. This Python function returns volts or amps for the selected channel.

```python
def convert(code, points):
    if code <= points[0][0]:
        return 0.0
    for (x0, y0), (x1, y1) in zip(points, points[1:]):
        if code <= x1:
            break
    return (y0 + (code - x0) * (y1 - y0) / (x1 - x0)) / 1000
```

For the example header, `convert(64, [[12.5,0],[115.5,4000]])` returns 2 A. Use `convert(voltage, header["voltage_mV"]["points"])` for its nominal voltage estimate. The desktop CSV keeps individual pairs. The meter's own CSV averages raw codes before calibration.

## Receiver acceptance checks

- Feed the vectors above one byte at a time, then concatenate and split them at every possible position. Verify identical decoded results. Drop one byte and check recovery at the next intact pair.
- Check that the bare command uses the firmware default and each explicit rate matches the JSON header. Reject an explicit rate mismatch. An attach must send no command.
- Split the acknowledgement and header across reads. Put the first pair in the same read as the header LF. Verify that no text enters the capture and the first pair survives.
- Attach mid-pair, disconnect mid-pair and reconnect with a new decoder. Confirm that no pair spans two sessions.
- On hardware, measure received pairs per monotonic second over a long capture. Compare against an independent ADC scan count if available. Deliberately stall the reader and confirm that valid tag order alone cannot establish continuity.

Firmware references include the [encoder and queue](../src/usb_cli/fast_stream.c), [USB batching](../src/usb_cli/stream.c), [mode transition](../src/runtime.c), [calibration curves](../src/meter_curve.c), [decoder tests](../tests/test_fast_stream.c) and [USB session tests](../tests/test_cli.c).

## Fast-mode accuracy and dual ADC sampling

Sequential sampling alternates ADC0 between PA4 and PA6. Dual ADC sampling dedicates one converter to each input. Both modes require a baseline check at the chosen rate.

### What the first board showed

[First-board tests](bench-measurements.md#delivery) measured 50,001.6 and 100,003.2 pairs/s with sequential sampling. The 100 kHz USB run delivered 4,501,095 pairs in 45.009 s. The DMA and host counts agreed, with zero tag errors and zero reported ADC faults. A separate [rate sweep](bench-measurements.md#separating-trigger-rate-from-sample-time) found large errors in the raw DMA buffer, before USB encoding.

The supply measured 24.183 V at the input with no external load. This was a spot reading. Each row below is a 30-pair snapshot after settling, taken in one boot without recalibrating between settings. The last two columns apply the [later five-channel calibration](bench-measurements.md#default-calibration) in [settings_store.c](../src/settings_store.c) to the raw means. They show what a receiver using those defaults would infer. The original tests used different curves.

| Pair rate | Sampling cycles | PA4 mean | PA6 mean | Inferred voltage | Apparent current |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 20 kHz | 71.5 | 1,836.80 | 105.93 | 23.777 V | 0.344 A |
| 20 kHz | 239.5 | 1,847.50 | 105.87 | 23.916 V | 0.340 A |
| 50 kHz | 71.5 | 1,820.27 | 123.57 | 23.560 V | 1.335 A |
| 50 kHz | 41.5 | 1,817.83 | 124.07 | 23.529 V | 1.363 A |
| 100 kHz | 41.5 | 1,776.73 | 151.57 | 22.991 V | 2.914 A |

The rows correspond to `supplied_rate` steps 2, 8, 1, 10 and 11 in [bench-adc.csv](bench-adc.csv). At 20 kHz a longer sampling window recovered about 11 voltage counts while current barely changed. At the same 41.5 cycles, doubling the rate from 50 to 100 kHz added 27.5 current counts.

The strongest evidence for channel interaction came from [changing just the first channel](bench-measurements.md#changing-the-preceding-channel). At 50 kHz, PA6 read 102.20 counts after the knob at minimum, 124.00 after PA4 and 139.27 after PA3. After disconnecting the supply, PA6 still read 102.20 after the knob but fell to 102.03 after PA4. A fixed current zero cannot remove a bias that follows input voltage.

One plausible mechanism is charge transfer as the ADC switches between inputs. At a 3.3 V reference the two meter readings correspond to roughly 1.50 V and 0.08 V at the pins. The [GD32F103xx datasheet, Rev 3.3, tables 2-8 and 4-34](https://www.gd32mcu.com/data/documents/datasheet/GD32F103xx%20Datasheet_Rev3.3.pdf#page=43) lists both pins on both ADCs and up to 32 pF of sampling capacitance for the xB device. Dedicating one ADC to each pin removes that repeated channel change. Divider loading, amplifier settling, reference variation and differences between ADCs could still affect accuracy. The sweep does not establish their individual contributions.

### Dual ADC observations

Dual ADC builds include [first-board defaults and no-load measurements](bench-measurements.md#dual-adc-calibration) for the meter and both stream endpoints. A valid settings record replaces these defaults in full. When the firmware imports factory current calibration, it leaves fast current slots empty so the receiver uses that meter's current curve. Sequential builds retain the [earlier meter defaults](bench-measurements.md#default-calibration) with empty fast slots.

Earlier bench tests used fixed-rate images and temporary probe settings, before the rate argument was implemented. At about 24 V with a 71.5-cycle sampling window, raw DMA snapshots converted with the meter calibration indicated 0.181 A unloaded and 4.854 A at a nominal 5 A load at 50 kHz. At 100 kHz those readings were 0.779 A and 5.373 A. Check both zero and gain at the selected rate.

In a separate 200 kHz USB test the PC received about 154,000 pairs/s and the device dropped 22.9% of the produced pairs. Tags still appeared valid. Treat that build as experimental.

### How the ADCs stay synchronized

The dual ADC build uses **regular parallel mode**. TIMER2's internal CH0 reference triggers ADC0 once per pair. The GD32 synchronization hardware starts ADC1 on the same event. Both use the same 12 MHz ADC clock, one regular rank each, equal sampling times and continuous conversion disabled. Each pair starts from a fresh common trigger. No software timing or matching of independent DMA streams is required.

```text
TIMER2 CH0 reference → TRGO → ADC0 regular trigger
                                  │
                        ┌─────────┴─────────┐
                        ▼                   ▼
                  ADC0 CH4 (PA4)      ADC1 CH6 (PA6)
                     voltage             current
                        ▼                   ▼
                  bits 15..0           bits 31..16
                        └─────────┬─────────┘
                           ADC_RDATA(ADC0)
                                  │
                       DMA0 CH0, one 32-bit word
```

The [GD32F10x User Manual, §§11.5–11.5.2, pp. 223–224](https://www.internetsomething.com/autoolx50/GD32F10x_User_Manual_EN_V2.0.pdf#page=223) specifies an important detail. Enable the regular external trigger on **both** ADCs. Select TIMER2 TRGO on ADC0 and the software source (`ADC0_1_2_EXTTRIG_REGULAR_NONE`) on ADC1. Do not issue a software start on ADC1. This keeps unrelated external events from starting the slave independently. Enable ADC0 DMA so the master data register contains both results.

| Configuration | Sampling window per input | Pair conversion time | Time left in period¹ | Nominal current delay |
| --- | ---: | ---: | ---: | ---: |
| Sequential 50 kHz | 71.5 cycles / 5.96 µs | 14 µs | 6 µs | 7 µs |
| Sequential 100 kHz | 41.5 cycles / 3.46 µs | 9 µs | 1 µs | 4.5 µs |
| Parallel 50 kHz | 71.5 cycles / 5.96 µs | 7 µs | 13 µs | 0 µs |
| Parallel 100 kHz | 71.5 cycles / 5.96 µs | 7 µs | 3 µs | 0 µs |
| Parallel 200 kHz | 41.5 cycles / 3.46 µs | 4.5 µs | 0.5 µs | 0 µs |

¹ Before trigger latency. Each ADC takes 12.5 conversion cycles in addition to the sampling window. Zero delay describes the programmed sampling offset. The analog paths can still have different response times.

### Firmware implementation

- The selected rate and ADC configuration determine the pair period, sampling window and header skew. The 10, 20, 25 and 40 kHz settings use the same sampling window as 50 kHz. [TIMER2](../inc/wm_hardware.h) counts at 72 MHz. Its reload value is `72000000 / rate_hz - 1`. The internal CH0 reference rises halfway through the period. Keep the CH0 pin output disabled because PA6 is the current input. The [update-event trigger failed on this board](bench-measurements.md#why-the-original-build-sent-only-a-header).
- [ADC setup](../src/middle/adc.c) selects `ADC_DAUL_REGULAL_PARALLEL` (the [SDK spelling](../libs/GD32F10x_standard_peripheral/Include/gd32f10x_adc.h)). Both converters have bounded calibration waits. TIMER2 starts after DMA is armed. A fault stops the timer, both converters and DMA. Recovery discards partial data and restarts the same mode and rate at the first pair. The five-channel settings-save path still reuses its calibration.
- **DMA counts transfers.** The same aligned 120-byte circular buffer holds 30 packed 32-bit transfers in parallel mode or 60 halfword transfers in sequential mode. The interrupt checks the DMA write position in the appropriate units. Little-endian SRAM places voltage before current in either mode. The driver validates each code and publishes 30 halfwords per [fast callback](../inc/middle/adc.h), giving 15 pairs per USB write.
- [Host tests](../tests/test_adc.c) model separate register banks for ADC0 and ADC1, trigger settings, calibration failures, DMA widths, half/full boundaries, overrun and restart. A packed word of `0x01230ABC` gives voltage `0xABC`, current `0x123` and wire bytes `3C 6A A3 C4`. The [CLI](../tests/test_cli.c) and [receiver](../tests/test_usb_stream_rx.py) tests cover timing metadata and timestamps.

### 200 kHz bench test

**Two limits to check independently.** At 12 MHz the ADC has 60 clocks per trigger and uses 54 for acquisition and conversion. Only six clocks remain for trigger latency and margin. The CPU has 5,400 cycles between DMA completions. The host must sustain about 13.33 short USB transfers per millisecond. A 2.4 ms stall can fill the entire device queue.

1. Establish a control run with dual 100 kHz, then repeat with the 200 kHz image. Use the same board, cable, USB port, input voltage and load. Leave the servo disconnected. From a fresh console use [the counter](#long-run-sample-count) before running the GUI. Start with 60 seconds, then repeat for 600 seconds. Use `--attach --rate 200000` for the second run at 200 kHz if the first left the meter streaming.
2. At 200 kHz expect about **12 million pairs in 60 seconds** and **120 million in 600 seconds**. Record elapsed time, pair count, rate error and unexpected tags. Compare with the producer counter over matched intervals. With a debugger, inspect `pairs.total`, `pairs.dropped`, `pairs.discarded` and `app.faults` at the end. Avoid halting the MCU during the measurement.
3. If the producer itself runs slow, check TIMER2, accepted ADC triggers and DMA faults. If the producer keeps up and drops rise, investigate USB service and PC read stalls. If only the host count is low, check capture boundaries and buffering. Test intentional stalls and reconnects separately. Valid tags alone cannot establish continuity.
4. For accuracy tests, use `python tools/usb_stream_rx.py COM5 --log run.bin` on a fresh boot. Keep the JSON sidecar and compare the raw startup transient and steady-state means and standard deviations across several boots. Repeat at 50 and 100 kHz in both acquisition modes. Keep calibration fixed.
5. Measure unloaded current with the supply disconnected and the input verified near zero, then at an intermediate voltage and near 24 V. Repeat at known 1, 3 and 5 A loads within equipment ratings. Record actual terminal voltage and load readback. Compare the change in unloaded PA6 with voltage, PA4 error against the voltmeter and current error under load. Inspect signed residuals before zero clamping. Verify both channels respond independently.
6. Repeat the comparison at 10, 20, 25 and 40 kHz. Record zero and gain at each rate before drawing conclusions from any one load level.

**Release decision.** Record results in [bench-measurements.md](bench-measurements.md). Before changing defaults, confirm the accuracy improvement exceeds run-to-run scatter, loaded accuracy is preserved and uninterrupted delivery passes without ADC faults, queue drops or tag errors. Verify normal metering and CSV after reboot. Evaluate 200 kHz independently of the lower rates.
