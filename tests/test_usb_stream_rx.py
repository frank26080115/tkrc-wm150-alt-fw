"""Exercise the receiver offline, including its real Qt controls and log writer."""

import csv
import io
from itertools import chain, repeat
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


def calibrated_header(rate=50000):
    # Simulate independently edited slow points, a B-only voltage reference
    # and two current references whose gains also change with frequency.
    return dict(rx.DEMO, rate_hz=rate, current_delay_ns=0,
                current_mA={"source": "measured", "points": [[4, 0], [204, 4000]]},
                calibration={
                    "rates_hz": [10000, 100000], "dual": True, "fast_dual": True,
                    "voltage_mV": {"slow": [None, None, None],
                                   "low": [[0, 0], None, [1496, 20000]],
                                   "high": [[9, 0], None, [1586, 20000]]},
                    "current_mA": {"slow": [[4, 0], [204, 4000], None],
                                   "low": [[10.5, 0], [110.5, 1000], [210.5, 3000]],
                                   "high": [[28.5, 0], [173.5, 1000], [318.5, 3000]]},
                })


class ReceiverTests(unittest.TestCase):
    def test_stream_handshake(self):
        payload = b"\n\x40\x80\xc0"
        wire = io.BytesIO(b"> start_fast\r\nOK\r\n" + json.dumps(rx.DEMO).encode() + b"\n" + payload)
        commands = []
        port = SimpleNamespace(read=wire.read, write=commands.append)
        stop = Event()
        # The first prompt times out. Toggling DTR obtains a fresh one.
        with patch.object(rx.time, "monotonic", side_effect=chain([0, 6], repeat(7))):
            self.assertEqual(rx.start_stream(port, stop), rx.DEMO)
        self.assertTrue(port.dtr)
        self.assertEqual(commands, [b"start_fast\r"])
        self.assertEqual(wire.read(), payload)
        stop.set()
        with self.assertRaises(InterruptedError):
            rx.start_stream(port, stop)
        self.assertEqual(len(commands), 1)

    def test_extended_header_boundary(self):
        header = dict(calibrated_header(), extra="x" * 8192)
        payload = b"\n\x40\x80\xc0"
        wire = io.BytesIO(b"> start_fast\r\nOK\r\n" + json.dumps(header).encode() + b"\n" + payload)
        port = SimpleNamespace(read=wire.read, write=lambda data: None)
        self.assertEqual(rx.start_stream(port, Event()), header)
        self.assertEqual(wire.read(), payload)

    def test_legacy_header_rejected_on_start_and_attach(self):
        old = dict(rx.DEMO, firmware="v2.0")
        del old["calibration"]
        wire = io.BytesIO(b"> start_fast\r\nOK\r\n" + json.dumps(old).encode() + b"\n")
        port = SimpleNamespace(read=wire.read, write=lambda data: None)
        with self.assertRaisesRegex(ValueError, "v2.1"):
            rx.start_stream(port, Event())
        with self.assertRaisesRegex(ValueError, "v2.1"):
            rx.History(old)

    def test_unterminated_header_times_out(self):
        wire = io.BytesIO(b"> start_fast\r\nOK\r\n{")
        port = SimpleNamespace(read=wire.read, write=lambda data: None)
        with patch.object(rx.time, "monotonic", side_effect=lambda: 6 if wire.tell() == len(wire.getvalue()) else 0):
            with self.assertRaises(TimeoutError):
                rx.start_stream(port, Event())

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

    def test_fast_calibration(self):
        for rate in rx.SAMPLE_RATES:
            with self.subTest(rate=rate):
                header = calibrated_header(rate)
                tables, sources = rx.calibration_with_sources(header)
                self.assertEqual(sources, ["fast", "fast"])
                # Voltage B moves one ADC count per kHz.
                self.assertEqual(tables[0, 1486 + rate // 1000], 20)
                fraction = (rate - 10000) / 90000
                zero, span = 10.5 + 18 * fraction, 100 + 45 * fraction
                self.assertEqual(tables[1, int(zero)], 0)
                self.assertAlmostEqual(tables[1, 81], (81 - zero) / span)
                self.assertAlmostEqual(tables[1, 200], 1 + 2 * (200 - zero - span) / span)
        header = calibrated_header()
        header["current_delay_ns"] = 7000
        header["calibration"].update(dual=False, fast_dual=False)
        for key in ("low", "high"):
            header["calibration"]["current_mA"][key][2] = None
        self.assertAlmostEqual(rx.calibration(header)[1, 200], (200 - 18.5) / 120)

    def test_first_board_dual_calibration(self):
        fixture = Path(__file__).resolve().parents[1] / "docs/bench-dual-adc-50khz.json"
        header = json.loads(fixture.read_text(encoding="utf-8"))
        tables, sources = rx.calibration_with_sources(header)
        self.assertEqual(sources, ["fast", "fast"])
        self.assertAlmostEqual(tables[0, 1859], 24.205184, places=6)
        self.assertAlmostEqual(tables[1, 104], 0.027537, places=6)

        # The 3 A check was left out of the fit. Both means fall on A–B.
        for rate, mean, expected_ma in [(10000, 148.4653, 2998), (100000, 166.0764, 3001)]:
            amps = rx.calibration(dict(header, rate_hz=rate))[1]
            measured = np.interp(mean, np.arange(4096), amps)
            self.assertEqual(round(measured * 1000), expected_ma)

    def test_fast_calibration_fallback(self):
        for change in ({"dual": False}, {"fast_dual": None}, {"rates_hz": [10000, 50000]}):
            header = calibrated_header()
            header["calibration"].update(change)
            self.assertEqual(rx.calibration_with_sources(header)[1], ["nominal", "meter"])
        self.assertEqual(rx.calibration_with_sources(calibrated_header(200000))[1], ["nominal", "meter"])

        for replacement in (None, [], [None, [110, 1000], [200, 3000]], [[10, 0], None, None],
                            [[10, 0], [110, 1000], None], [[10, 0], [110, 900], [200, 3000]],
                            [[10, 0], [8, 1000], [200, 3000]], [[10, 0], [110, 1000], [4095, 3000]],
                            [[10, 0], ["bad", 1000], [200, 3000]]):
            with self.subTest(replacement=replacement):
                header = calibrated_header()
                header["calibration"]["current_mA"]["high"] = replacement
                tables, sources = rx.calibration_with_sources(header)
                self.assertEqual(sources, ["fast", "meter"])
                self.assertEqual(tables[0, 1536], 20)
                self.assertEqual(tables[1, 204], 4)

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

    def test_calibrated_logs(self):
        self.check_serial_and_logs(50000, 0, calibrated=True)

    def check_serial_and_logs(self, rate, delay, sample_rate=None, calibrated=False):
        header = calibrated_header(rate) if calibrated else dict(rx.DEMO, rate_hz=rate, current_delay_ns=delay)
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
                    self.assertEqual(rows[1]["voltage_V"], "20.000000" if calibrated else "19.875000")
                    self.assertEqual(rows[1]["current_A"], "66.941667" if calibrated else "160.000000")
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
