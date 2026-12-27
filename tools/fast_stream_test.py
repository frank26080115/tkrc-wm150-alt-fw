"""Count WM150 voltage/current pairs over a timed PC STREAM MODE capture."""

import argparse
import json
import math
from time import monotonic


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
    while len(line) < 512:
        if cancelled and cancelled.is_set():
            raise InterruptedError("Capture cancelled")
        if monotonic() >= deadline:
            raise TimeoutError("Incomplete WM150 stream header")
        line.extend(port.read(1))
        if line.endswith(b"\n"):
            header = json.loads(line.decode("ascii"))
            if (not isinstance(header, dict) or header.get("format") != "wm150-v1"
                    or header.get("rate_hz") not in (50000, 100000)):
                raise ValueError("Unsupported WM150 header")
            return header
    raise ValueError("Oversized WM150 stream header")


def start_stream(port, cancelled=None):
    """Enter terminal fast mode from a fresh console and read its metadata."""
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
    port.write(b"start_fast\r")
    expect(port, b"start_fast\r\nOK\r\n", cancelled)
    return read_header(port, cancelled)


def measure(port, seconds, attach=False):
    port.dtr = True
    header = None if attach else start_stream(port)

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


def main():
    parser = argparse.ArgumentParser(description=__doc__,
        epilog="Check the servo first. The meter holds PWM and ignores the knob until MCU reset.")
    parser.add_argument("port", help="CDC port, e.g. COM5 or /dev/ttyACM0")
    parser.add_argument("--seconds", type=float, default=60, help="measurement duration (default 60)")
    parser.add_argument("--rate", type=float, help="override header rate for comparison, or supply it on attach")
    parser.add_argument("--attach", action="store_true", help="already streaming, send no command")
    args = parser.parse_args()
    if not all(math.isfinite(n) and n > 0 for n in (args.seconds, args.rate) if n is not None):
        parser.error("--seconds and --rate must be finite and positive")

    try:
        import serial
    except ImportError:
        parser.error("Install pySerial with python -m pip install pyserial")

    print(f"Measuring {args.seconds:g} s after 1 s warm-up. PWM stays held until MCU reset.",
          flush=True)
    try:
        with serial.Serial(args.port, 115200, timeout=0.05, write_timeout=1,
                           xonxoff=False, rtscts=False, dsrdtr=False) as port:
            count, elapsed, header = measure(port, args.seconds, args.attach)
    except (OSError, ValueError) as error:
        raise SystemExit(f"Capture failed. {error}") from error

    actual = count.pairs / elapsed
    print(f"{count.pairs:,} pairs in {elapsed:.6f} s = {actual:,.3f} pairs/s")
    rate = args.rate or (header and header["rate_hz"])
    if rate:
        print(f"Expected {rate * elapsed:,.1f} pairs at {rate:g} Hz "
              f"({(actual / rate - 1) * 100:+.4f}% rate difference)")
    print(f"{count.mismatches:,} unexpected tags. Whole-pair loss is invisible to tags.")


if __name__ == "__main__":
    main()
