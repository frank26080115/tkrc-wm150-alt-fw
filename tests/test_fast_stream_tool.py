"""Offline tests of the PC sample counter. No pySerial or device required."""

import unittest
from unittest.mock import patch

from tools import fast_stream_test as tool


PAIR = b"\x3c\x6a\xa3\xc4"


class Port:
    """Use the requested pair rate as a simulated delivery clock."""

    def __init__(self, rate, attach):
        self.rate = rate
        self.now = 0
        self.pending = PAIR[1:] if attach else b"> "
        self.writes = []

    def write(self, data):
        self.writes.append(data)
        self.pending = (b'start_fast\r\nOK\r\n{"format":"wm150-v1","rate_hz":%d}\n'
                        % self.rate) + PAIR

    def read(self, size):
        if self.pending:
            n = min(size, 3)
            part, self.pending = self.pending[:n], self.pending[n:]
            return part
        self.now += 0.005
        return PAIR * (self.rate // 200)


class FastStreamTests(unittest.TestCase):
    def test_header_boundary(self):
        port = Port(50000, False)
        port.pending = b'{"format":"wm150-v1","rate_hz":50000}\n\n\x40\x80\xc0'
        self.assertEqual(tool.read_header(port)["rate_hz"], 50000)
        self.assertEqual(port.pending, b"\n\x40\x80\xc0")
        port.pending = b"x" * 512
        with self.assertRaises(ValueError):
            tool.read_header(port)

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
        for rate in (50000, 100000):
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
