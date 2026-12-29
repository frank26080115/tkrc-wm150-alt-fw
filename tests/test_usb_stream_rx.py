"""Exercise the receiver offline, including its real Qt controls and log writer."""

import csv
import io
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Event
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
try:
    import numpy as np
    from PySide6.QtWidgets import QApplication, QFileDialog
except ImportError as exc:
    raise unittest.SkipTest("GUI tests need PySide6 and numpy") from exc

from tools import usb_stream_rx as rx


class ReceiverTests(unittest.TestCase):
    def test_stream_handshake(self):
        payload = b"\n\x40\x80\xc0"
        wire = io.BytesIO(b"> start_fast\r\nOK\r\n" + json.dumps(rx.DEMO).encode() + b"\n" + payload)
        commands = []
        port = SimpleNamespace(read=wire.read, write=commands.append)
        stop = Event()
        # The first prompt times out. Toggling DTR obtains a fresh one.
        with patch.object(rx.time, "monotonic", side_effect=iter([0, 6] + [7] * 600)):
            self.assertEqual(rx.start_stream(port, stop), rx.DEMO)
        self.assertTrue(port.dtr)
        self.assertEqual(commands, [b"start_fast\r"])
        self.assertEqual(wire.read(), payload)
        stop.set()
        with self.assertRaises(InterruptedError):
            rx.start_stream(port, stop)
        self.assertEqual(len(commands), 1)

    def test_invalid_sample_rate(self):
        for options in (["125000"], ["200000"], ["50000", "--attach", "log.json"], ["50000", "--fake"]):
            with patch("sys.stderr", io.StringIO()), self.assertRaises(SystemExit):
                rx.arguments(["--sample-rate", *options])
        wire = io.BytesIO(b"> start_fast 25000\r\nOK\r\n" + json.dumps(rx.DEMO).encode() + b"\n")
        commands = []
        port = SimpleNamespace(read=wire.read, write=commands.append)
        with self.assertRaises(ValueError):
            rx.start_stream(port, Event(), 125000)
        self.assertFalse(commands)
        with self.assertRaisesRegex(ValueError, "50000"):
            rx.start_stream(port, Event(), 25000)

    def test_port_selection(self):
        other = SimpleNamespace(device="COM1", vid=None, pid=None)
        meter = SimpleNamespace(device="COM3", vid=0x28E9, pid=0x018A)
        self.assertEqual(rx.autodetect([other, meter]), "COM3")
        for ports in ([other], [meter, SimpleNamespace(device="COM4", vid=meter.vid, pid=meter.pid)]):
            with self.assertRaises(ValueError):
                rx.autodetect(ports)
        self.assertEqual(rx.arguments(["--fake", "--log", "demo.csv"]).log, Path("demo.csv"))

    def test_tag_recovery(self):
        wire = bytes.fromhex("6a a3 c4 0a 40 80 c0 3c 6a a3 3c 6a a3 c4 3f 7f bf ff")
        for n in range(1, len(wire) + 1):
            d = rx.Decoder()
            codes = np.concatenate([d.feed(wire[i:i+n]) for i in range(0, len(wire), n)], axis=1)
            self.assertEqual(codes.tolist(), [[10, 0xABC, 4095], [0, 0x123, 4095]])
            self.assertEqual(d.skipped, 6)
            self.assertEqual(d.tail, b"")

    def test_calibration(self):
        tables = rx.calibration(rx.DEMO)
        self.assertEqual(tables[0, 1536], 19.875)
        self.assertEqual(tables[1, 4095], 160)
        curve = {"points": [[100.5, 0], [1100, 5000], [1600, 10000]]}
        amps = rx.calibration(dict(rx.DEMO, current_mA=curve))[1]
        self.assertEqual(amps[[100, 1100, 1350, 2000]].tolist(), [0, 5, 7.5, 14])
        self.assertAlmostEqual(amps[101], .5 * 5 / 999.5)
        with self.assertRaises(ValueError):
            rx.calibration(dict(rx.DEMO, current_mA={"points": [[2, 0], [2, 1]]}))

    def test_envelope_and_ring(self):
        values = np.full(10001, 789, dtype=np.uint16)
        values[124:126] = [4095, 0]
        values[-2] = 2
        idx = rx.envelope(values, 320)
        self.assertTrue((idx[1:] >= idx[:-1]).all())
        self.assertTrue({124, 125, len(values) - 2}.issubset(idx))
        low, height = rx.scale(np.array([.7, 4.14]), 4)
        self.assertLessEqual(low, .7)
        self.assertGreaterEqual(low + height, 4.14)
        with patch.object(rx, "HISTORY", 1):
            h = rx.History(rx.DEMO)
        codes = rx.Decoder().feed(rx.simulated(0, 62000))
        h.append(codes[:, :49000], 0)
        h.append(codes[:, 49000:], 0)
        first, view = h.snapshot(1)
        self.assertEqual(first, 12000)
        np.testing.assert_array_equal(view, codes[:, -50000:])

    def test_serial_and_logs(self):
        for rate, delay in ((50000, 7000), (100000, 4500), (50000, 0), (100000, 0), (200000, 0)):
            with self.subTest(rate=rate, delay=delay):
                self.check_serial_and_logs(rate, delay)

    def test_selected_rate_and_logs(self):
        for rate in (10000, 20000, 25000, 40000, 50000, 100000):
            with self.subTest(rate=rate):
                self.check_serial_and_logs(rate, 0, sample_rate=rate)

    def check_serial_and_logs(self, rate, delay, sample_rate=None):
        header = dict(rx.DEMO, rate_hz=rate, current_delay_ns=delay)
        payload = bytes.fromhex("0a 40 80 c0 00 58 bf ff")
        command = b"start_fast\r" if sample_rate is None else f"start_fast {sample_rate}\r".encode()
        wire = command + b"\nOK\r\n" + json.dumps(header).encode() + b"\n" + payload

        class Port:
            data = None

            def __enter__(self):
                self.data = io.BytesIO(b"> ")
                return self

            def __exit__(self, *args):
                pass

            def write(self, command):
                self.command = command
                self.data = io.BytesIO(wire)

            def read(self, n):
                chunk = self.data.read(min(n, 3))
                if not chunk:
                    capture.stop.set()
                return chunk

        with TemporaryDirectory() as tmp:
            for ext in ("csv", "bin"):
                path = Path(tmp) / ("run." + ext)
                options = [] if sample_rate is None else ["--sample-rate", str(sample_rate)]
                with patch.dict("sys.modules", {"serial.tools": SimpleNamespace(list_ports=None)}):
                    args = rx.arguments(["COM3", "--log", str(path), *options])
                capture = rx.Capture(args)
                errors, histories = [], []
                capture.failed.connect(errors.append)
                capture.ready.connect(histories.append)
                device = Port()
                with patch.dict("sys.modules", serial=SimpleNamespace(Serial=lambda *a, **kw: device)):
                    capture.run()
                self.assertEqual(errors, [])
                self.assertEqual(device.command, command)
                self.assertEqual(histories[0].total, 2)
                self.assertEqual(histories[0].rate, rate)
                self.assertAlmostEqual(histories[0].delay, delay * 1e-9)
                self.assertEqual(json.loads(Path(str(path) + ".json").read_text()), header)
                if ext == "bin":
                    self.assertEqual(path.read_bytes(), payload)
                else:
                    with path.open() as f:
                        rows = list(csv.DictReader(f))
                    self.assertEqual(len(rows), 2)
                    self.assertEqual(rows[0]["voltage_raw"], "10")
                    self.assertEqual(rows[1]["voltage_V"], "19.875000")
                    self.assertEqual(rows[1]["current_A"], "160.000000")
                    self.assertEqual(rows[1]["voltage_time_s"], f"{1 / rate:.9f}")
                    self.assertEqual(rows[1]["current_time_s"], f"{1 / rate + delay * 1e-9:.9f}")
                capture.run()
                self.assertIn("new file", errors[-1])

    def test_fake_gui(self):
        app = QApplication.instance() or QApplication([])

        def wait_until(condition):
            deadline = time.monotonic() + 5
            while not condition():
                app.processEvents()
                time.sleep(.01)
                self.assertLess(time.monotonic(), deadline)

        with TemporaryDirectory() as tmp:
            path = Path(tmp) / "demo.bin"
            win = rx.Window(rx.arguments(["--fake", "--log", str(path)]))
            try:
                win.show()
                plot = win.plot
                wait_until(lambda: win.pause.isEnabled())
                self.assertEqual(plot.span, 10)
                win.pause.click()
                first = plot.frozen[1].shape[1]
                wait_until(lambda: plot.history.total > first + 10000)
                self.assertEqual(plot.frozen[1].shape[1], first)
                plot.zoom(.01)
                plot.move_to(.001)
                self.assertAlmostEqual(plot.span, .1)
                win.pause.click()
                self.assertIsNone(plot.frozen)
                win.stop.click()
                wait_until(lambda: plot.stopped)
                self.assertEqual(path.stat().st_size, 4 * plot.history.total)
                plot.reset()
                png = Path(tmp) / "capture.png"
                with patch.object(QFileDialog, "getSaveFileName", return_value=(str(png), "")):
                    win.save.click()
                self.assertTrue(png.read_bytes().startswith(b"\x89PNG"))
            finally:
                win.close()


if __name__ == "__main__":
    unittest.main()
