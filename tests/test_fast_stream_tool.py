"""Offline tests of the PC sample counter. No pySerial or device required."""

import io
import json
from pathlib import Path
import unittest
from unittest.mock import patch

from tools import fast_stream_test as tool


PAIR = b"\x3c\x6a\xa3\xc4"
HEADER = json.loads((Path(__file__).resolve().parents[1] /
                     "docs/bench-dual-adc-50khz.json").read_text(encoding="utf-8"))


class Port:
    """Use the requested pair rate as a simulated delivery clock."""

    def __init__(self, rate, attach):
        self.rate = rate
        self.now = 0
        self.pending = PAIR[1:] if attach else b"> "
        self.writes = []

    def write(self, data):
        self.writes.append(data)
        header = json.dumps(dict(HEADER, rate_hz=self.rate)).encode("ascii")
        self.pending = data + b"\nOK\r\n" + header + b"\n" + PAIR

    def read(self, size):
        if self.pending:
            n = min(size, 3)
            part, self.pending = self.pending[:n], self.pending[n:]
            return part
        # A 1 ms read represents a whole number of pairs at every supported rate.
        self.now += 0.001
        return PAIR * (self.rate // 1000)


class FastStreamTests(unittest.TestCase):
    def test_header_boundary(self):
        port = Port(50000, False)
        header = dict(HEADER, extra="x" * 8192)
        port.pending = json.dumps(header).encode("ascii") + b"\n\n\x40\x80\xc0"
        self.assertEqual(tool.read_header(port), header)
        self.assertEqual(port.pending, b"\n\x40\x80\xc0")

    def test_legacy_header_and_missing_lf(self):
        port = Port(50000, False)
        port.pending = b'{"format":"wm150-v1","rate_hz":50000}\n' + PAIR
        with self.assertRaisesRegex(ValueError, "v2.1"):
            tool.read_header(port)
        self.assertEqual(port.pending, PAIR)
        with patch.object(tool, "monotonic", side_effect=[0, 0, 6]):
            with self.assertRaises(TimeoutError):
                tool.read_header(io.BytesIO(b"{"))

    def test_alignment(self):
        data = b"\x00\x40\x80\xc0" + PAIR + b"\x3f\x7f\xbf\xff"
        for split in range(len(data) + 1):
            count = tool.PairCounter()
            count.feed(data[:split])
            count.feed(b"")
            count.feed(data[split:])
            self.assertEqual((count.pairs, count.mismatches), (3, 0))
        for lost in range(4, 8):
            count = tool.PairCounter()
            count.feed(data[:lost])
            count.feed(data[lost + 1:])
            self.assertEqual(count.pairs, 2)
            self.assertGreater(count.mismatches, 0)

    def test_steady_rate(self):
        for rate in (50000, 100000, 200000):
            for attach in (False, True):
                port = Port(rate, attach)
                with patch.object(tool, "monotonic", lambda: port.now):
                    count, elapsed, header = tool.measure(port, 2, attach)
                self.assertEqual(header and header["rate_hz"], None if attach else rate)
                self.assertEqual(port.writes, [] if attach else [b"start_fast\r"])
                self.assertTrue(port.dtr)
                self.assertGreaterEqual(elapsed, 2)
                self.assertAlmostEqual(count.pairs, rate * elapsed)
                self.assertEqual(count.mismatches, 0)

    def test_sample_rate(self):
        for rate in (10000, 20000, 25000, 40000, 50000, 100000):
            with self.subTest(rate=rate):
                args = tool.arguments(["COM5", "--sample-rate", str(rate)])
                port = Port(rate, False)
                with patch.object(tool, "monotonic", lambda: port.now):
                    count, elapsed, header = tool.measure(port, 1, sample_rate=args.sample_rate)
                self.assertEqual(port.writes, [f"start_fast {rate}\r".encode()])
                self.assertEqual(header["rate_hz"], rate)
                self.assertAlmostEqual(count.pairs, rate * elapsed)

    def test_invalid_sample_rate(self):
        for options in (["125000"], ["200000"], ["10000", "--attach"]):
            with patch("sys.stderr", io.StringIO()), self.assertRaises(SystemExit):
                tool.arguments(["COM5", "--sample-rate", *options])
        self.assertIsNone(tool.arguments(["COM5", "--rate", "200000"]).sample_rate)
        port = Port(50000, False)
        with self.assertRaises(ValueError):
            tool.start_stream(port, sample_rate=125000)
        with self.assertRaises(ValueError):
            tool.measure(port, 1, attach=True, sample_rate=40000)
        self.assertFalse(port.writes)
        with self.assertRaisesRegex(ValueError, "50000"):
            tool.start_stream(port, sample_rate=40000)

    def test_no_payload_timeout(self):
        port = Port(0, False)
        with patch.object(tool, "monotonic", lambda: port.now):
            with self.assertRaises(TimeoutError):
                tool.measure(port, 2, attach=True)

    def test_missing_open_prompt(self):
        class PurgedPort(Port):
            def read(self, size):
                if self.now < 5:
                    self.now += 1
                    return b""
                return super().read(size)

        port = PurgedPort(50000, False)
        with patch.object(tool, "monotonic", lambda: port.now):
            count, elapsed, _ = tool.measure(port, 1)
        self.assertEqual(port.writes, [b"start_fast\r"])
        self.assertAlmostEqual(count.pairs, 50000 * elapsed)


if __name__ == "__main__":
    unittest.main()
