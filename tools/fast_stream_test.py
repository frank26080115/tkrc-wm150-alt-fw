"""Count WM150 voltage/current pairs over a timed PC STREAM MODE capture."""

import argparse
import json
import math
from time import monotonic

SAMPLE_RATES = (10000, 20000, 25000, 40000, 50000, 100000)
HEADER_RATES = SAMPLE_RATES + (200000,)  # Experimental build default.


class PairCounter:
    """Only tag order matters for counting. All 12-bit values are valid."""

    def __init__(self):
        self.next_tag = 0
        self.pairs = 0
        self.mismatches = 0

    def feed(self, data):
        for byte in data:
            tag = byte >> 6
            if tag != self.next_tag:
                self.mismatches += 1
                self.next_tag = 1 if tag == 0 else 0
            elif tag == 3:
                self.pairs += 1
                self.next_tag = 0
            else:
                self.next_tag += 1


def expect(port, expected, cancelled=None):
    """Consume exactly the console response, leaving any binary data queued."""
    deadline = monotonic() + 5
    reply = bytearray()
    while len(reply) < len(expected):
        if cancelled and cancelled.is_set():
            raise InterruptedError("Capture cancelled")
        if monotonic() >= deadline:
            raise TimeoutError(f"Expected {expected!r}, got {bytes(reply)!r}")
        reply.extend(port.read(len(expected) - len(reply)))
        if not expected.startswith(reply):
            raise ValueError(f"Unexpected reply {bytes(reply)!r}. Check the port and --attach.")


def read_header(port, cancelled=None):
    """Consume through exactly one LF, even if the first voltage byte is LF."""
    line = bytearray()
    deadline = monotonic() + 5
    while True:
        if cancelled and cancelled.is_set():
            raise InterruptedError("Capture cancelled")
        if monotonic() >= deadline:
            raise TimeoutError("Incomplete WM150 stream header")
        line.extend(port.read(1))
        if line.endswith(b"\n"):
            header = json.loads(line.decode("ascii"))
            if (not isinstance(header, dict) or header.get("format") != "wm150-v1"
                    or not isinstance(header.get("calibration"), dict)
                    or type(header.get("rate_hz")) is not int or header["rate_hz"] not in HEADER_RATES):
                raise ValueError("Expected a WM150 v2.1 stream header with calibration")
            return header


def start_stream(port, cancelled=None, sample_rate=None):
    """Enter terminal fast mode from a fresh console and read its metadata."""
    if sample_rate is not None and (type(sample_rate) is not int or sample_rate not in SAMPLE_RATES):
        raise ValueError("Unsupported sample rate")
    command = b"start_fast" if sample_rate is None else f"start_fast {sample_rate}".encode("ascii")
    try:
        expect(port, b"> ", cancelled)
    except TimeoutError:
        # Some serial drivers purge the first prompt during open. Ask
        # for a fresh console without submitting any pending input.
        port.dtr = False
        port.dtr = True
        expect(port, b"> ", cancelled)
    if cancelled and cancelled.is_set():
        raise InterruptedError("Capture cancelled")
    port.write(command + b"\r")
    expect(port, command + b"\r\nOK\r\n", cancelled)
    header = read_header(port, cancelled)
    if sample_rate is not None and header["rate_hz"] != sample_rate:
        raise ValueError(f"Requested {sample_rate} Hz, meter reported {header['rate_hz']} Hz")
    return header


def measure(port, seconds, attach=False, sample_rate=None):
    if attach and sample_rate is not None:
        raise ValueError("Cannot select a sample rate on an active stream")
    # At 200 kHz a 4 KiB receive buffer covers just over 5 ms of Windows jitter.
    if hasattr(port, "set_buffer_size"):
        try:
            port.set_buffer_size(rx_size=256 * 1024)
        except OSError:
            pass  # Some CDC drivers manage their own buffers.
    port.dtr = True
    header = None if attach else start_stream(port, sample_rate=sample_rate)

    counter = PairCounter()
    deadline = monotonic() + 5
    while not counter.pairs:
        counter.feed(port.read(2048))
        if monotonic() >= deadline and not counter.pairs:
            raise TimeoutError("No tagged pairs received. Check the meter and --attach.")

    # Discard a second of startup traffic. Keep the decoder state across
    # every read and count pairs by the arrival of their final byte.
    warmup_end = monotonic() + 1
    while monotonic() < warmup_end:
        counter.feed(port.read(2048))
    counter.pairs = counter.mismatches = 0
    start = end = monotonic()
    while end - start < seconds:
        counter.feed(port.read(2048))
        end = monotonic()
    return counter, end - start, header


def arguments(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
        epilog="Check the servo first. The meter holds PWM and ignores the knob until MCU reset.")
    parser.add_argument("port", help="CDC port, e.g. COM5 or /dev/ttyACM0")
    parser.add_argument("--seconds", type=float, default=60, help="measurement duration (default 60)")
    parser.add_argument("--rate", type=float, help="override header rate for comparison, or supply it on attach")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--sample-rate", type=int, choices=SAMPLE_RATES,
                       help="request a pair rate in Hz (omit for the firmware default)")
    group.add_argument("--attach", action="store_true", help="already streaming, send no command")
    args = parser.parse_args(argv)
    if not all(math.isfinite(n) and n > 0 for n in (args.seconds, args.rate) if n is not None):
        parser.error("--seconds and --rate must be finite and positive")
    return args


def main():
    args = arguments()
    try:
        import serial
    except ImportError:
        raise SystemExit("Install pySerial with python -m pip install pyserial") from None

    print(f"Measuring {args.seconds:g} s after 1 s warm-up. PWM stays held until MCU reset.",
          flush=True)
    try:
        with serial.Serial(args.port, 115200, timeout=0.05, write_timeout=1,
                           xonxoff=False, rtscts=False, dsrdtr=False) as port:
            count, elapsed, header = measure(port, args.seconds, args.attach, args.sample_rate)
    except (OSError, ValueError) as error:
        raise SystemExit(f"Capture failed. {error}") from error

    if header:
        print(f"Header reports {header['rate_hz']:,} pairs/s, "
              f"current delay {header.get('current_delay_ns', 'unknown')} ns")
    actual = count.pairs / elapsed
    print(f"{count.pairs:,} pairs in {elapsed:.6f} s = {actual:,.3f} pairs/s")
    rate = args.rate or (header and header["rate_hz"])
    if rate:
        print(f"Expected {rate * elapsed:,.1f} pairs at {rate:g} Hz "
              f"({(actual / rate - 1) * 100:+.4f}% rate difference)")
    print(f"{count.mismatches:,} unexpected tags. Whole-pair loss is invisible to tags.")


if __name__ == "__main__":
    main()
