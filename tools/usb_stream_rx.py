"""WM150 USB oscilloscope. Run with --fake, a COM port, or no port to autodetect."""

import argparse
import json
import math
from pathlib import Path
import queue
import sys
import threading
import time

import numpy as np
from PySide6 import QtCore as C, QtGui as G, QtWidgets as W

SAMPLE_RATES = (10000, 20000, 25000, 40000, 50000, 100000)
HEADER_RATES = SAMPLE_RATES + (200000,)  # Experimental build default.
HISTORY = 60  # seconds of full-rate data retained for inspection
DEFAULT_SPAN = 10.0
TAGS = ["V_lo6", "V_hi6", "I_lo6", "I_hi6"]
DEMO = {
    "format": "wm150-v1", "firmware": "simulated", "rate_hz": 50000,
    "current_delay_ns": 0, "adc_bits": 12, "bytes_per_pair": 4, "tags": TAGS,
    "voltage_mV": {"source": "nominal", "points": [[0, 0], [1536, 19875]]},
    "current_mA": {"source": "nominal", "points": [[0, 0], [4095, 160000]]},
    "calibration": {
        "rates_hz": [10000, 100000], "slow_scan_us": 105,
        "dual": True, "fast_dual": False, "unsaved": False,
        "voltage_mV": {mode: [None] * 3 for mode in ("slow", "low", "high")},
        "current_mA": {mode: [None] * 3 for mode in ("slow", "low", "high")},
    },
}


def autodetect(ports):
    matches = [p.device for p in ports if (p.vid, p.pid) == (0x28E9, 0x018A)]
    if not matches:
        raise ValueError("No WM150 CDC port found. Specify a port or use --fake.")
    if len(matches) > 1:
        raise ValueError("Specify one of the matching ports: " + ", ".join(matches))
    return matches[0]


def start_stream(port, cancelled, sample_rate=None):
    """Complete the console handshake without consuming any binary samples."""
    def receive(expected=None):
        deadline = time.monotonic() + 5
        reply = bytearray()
        while True:
            if cancelled.is_set():
                raise InterruptedError("Capture cancelled")
            if time.monotonic() >= deadline:
                raise TimeoutError("Timed out waiting for the WM150 console")
            # The first sample byte can itself be LF. Stop at the header LF.
            reply.extend(port.read(1))
            if expected is None:
                if reply.endswith(b"\n"):
                    return json.loads(reply.decode("ascii"))
            elif not expected.startswith(reply):
                raise ValueError(f"Unexpected reply {bytes(reply)!r}. Check the port and --attach.")
            elif reply == expected:
                return

    if sample_rate is not None and (type(sample_rate) is not int or sample_rate not in SAMPLE_RATES):
        raise ValueError("Unsupported sample rate")
    command = b"start_fast" if sample_rate is None else f"start_fast {sample_rate}".encode("ascii")
    try:
        receive(b"> ")
    except TimeoutError:
        # A serial driver may discard the initial prompt when opening the port.
        port.dtr = False
        port.dtr = True
        receive(b"> ")
    if cancelled.is_set():
        raise InterruptedError("Capture cancelled")
    port.write(command + b"\r")
    receive(command + b"\r\nOK\r\n")
    header = receive()
    validate_header(header)
    if sample_rate is not None and header["rate_hz"] != sample_rate:
        raise ValueError(f"Requested {sample_rate} Hz, meter reported {header['rate_hz']} Hz")
    return header


def validate_header(header):
    """Require the v2.1 calibration block on both live and attached streams."""
    if (not isinstance(header, dict) or header.get("format") != "wm150-v1"
            or not isinstance(header.get("calibration"), dict)
            or type(header.get("rate_hz")) is not int or header["rate_hz"] not in HEADER_RATES
            or header.get("tags") != TAGS or header.get("bytes_per_pair") != 4
            or header.get("adc_bits") != 12 or type(header.get("current_delay_ns")) is not int
            or not 0 <= header["current_delay_ns"] < 1e9 / header["rate_hz"]):
        raise ValueError("Expected a WM150 v2.1 stream header with calibration")


def fast_points(header, name):
    """Interpolate matching ADC codes, or use the whole meter curve on fallback."""
    cal = header["calibration"]
    if (cal.get("rates_hz") != [10000, 100000]
            or type(cal.get("dual")) is not bool or cal["dual"] is not cal.get("fast_dual")):
        return None
    low, high = cal["rates_hz"]
    rate = header["rate_hz"]
    channel = cal.get(name)
    if not low <= rate <= high or not isinstance(channel, dict):
        return None
    lo, hi = channel.get("low"), channel.get("high")
    if not all(isinstance(row, list) and len(row) == 3 for row in (lo, hi)):
        return None

    # Slots are zero, A and B. Never borrow the other rate's missing data,
    # or a reference value from the separately editable slow points.
    points = []
    last_lo = last_hi = last_value = -1
    for slot, (left, right) in enumerate(zip(lo, hi)):
        if slot and left is None and right is None:
            continue
        if not all(isinstance(p, list) and len(p) == 2 and type(p[0]) in (int, float)
                   and 0 <= p[0] < 4095 and type(p[1]) is int for p in (left, right)):
            return None
        adc_lo, value = left
        adc_hi, other = right
        if (adc_lo <= last_lo or adc_hi <= last_hi or value != other
                or not last_value < value <= 0xffffffff or (slot == 0 and value != 0)):
            return None
        adc = adc_lo + (adc_hi - adc_lo) * (rate - low) / (high - low)
        points.append([adc, value])
        last_lo, last_hi, last_value = adc_lo, adc_hi, value
    return points if len(points) >= 2 else None


def calibration(header):
    """Build monotonic code-to-SI lookups, including last-segment extrapolation."""
    return calibration_with_sources(header)[0]


def calibration_with_sources(header):
    validate_header(header)
    codes = np.arange(4096)
    tables, sources = [], []
    for name in ("voltage_mV", "current_mA"):
        fast = fast_points(header, name)
        try:
            points = np.asarray(fast or header[name]["points"], dtype=float)
        except (KeyError, ValueError, TypeError, OverflowError) as exc:
            raise ValueError(f"Invalid {name} calibration") from exc
        if (points.shape not in ((2, 2), (3, 2)) or not np.isfinite(points).all()
                or points[0, 0] < 0 or points[0, 0] >= 4095 or points[0, 1] != 0
                or not (np.diff(points, axis=0) > 0).all()):
            raise ValueError(f"Invalid {name} calibration points")
        x, y = points.T
        values = np.interp(codes, x, y)
        values += np.maximum(0, codes - x[-1]) * (y[-1] - y[-2]) / (x[-1] - x[-2])
        tables.append(values / 1000)
        if fast:
            sources.append("fast")
        else:
            sources.append("nominal" if header[name].get("source") == "nominal" else "meter")
    return np.array(tables), sources


class Decoder:
    """A valid 0,1,2,3 tag sequence cannot overlap another one."""

    def __init__(self):
        self.tail = b""
        self.skipped = 0

    def feed(self, chunk):
        data = self.tail + chunk
        b = np.frombuffer(data, dtype=np.uint8)
        tags = b >> 6
        starts = np.flatnonzero((tags[:-3] == 0) & (tags[1:-2] == 1)
                                & (tags[2:-1] == 2) & (tags[3:] == 3))
        self.tail = b""
        for n in range(1, min(3, len(data)) + 1):
            if tags[-n:].tolist() == list(range(n)):
                self.tail = data[-n:]
                break
        self.skipped += len(data) - len(self.tail) - 4 * len(starts)
        codes = np.empty((2, len(starts)), dtype=np.uint16)
        for ch in range(2):
            i = starts + 2 * ch
            codes[ch] = (b[i] & 63) | ((b[i + 1] & 63).astype(np.uint16) << 6)
        return codes


def simulated(first, count):
    """A pulsed load with supply sag, ripple and a short turn-on transient."""
    t = np.arange(first, first + count) / DEMO["rate_hz"]
    phase = t % 2.4
    load = np.clip(np.minimum(phase - .35, 1.58 - phase) * 12, 0, 1)
    amps = (3.8 + 1.3 * np.sin(4.4 * t) + load * (13 + 4 * np.cos(3 * t))
            + 5 * np.exp(-((phase - .45) / .025) ** 2) + .14 * np.sin(260 * t))
    volts = 24.7 - .067 * amps + .24 * np.sin(1.9 * t) + .013 * np.sin(440 * t)
    v = np.rint(volts * 1536 / 19.875).astype(np.uint16)
    i = np.rint(amps * 4095 / 160).astype(np.uint16)
    return np.column_stack((v & 63, 64 | (v >> 6), 128 | (i & 63),
                            192 | (i >> 6))).astype(np.uint8).tobytes()


class History:
    """A single writer appends pairs. The GUI copies only the requested window."""

    def __init__(self, header):
        self.tables, self.sources = calibration_with_sources(header)
        self.rate = int(header["rate_hz"])
        self.delay = header["current_delay_ns"] * 1e-9
        self.capacity = self.rate * HISTORY
        self.buffer = np.empty((2, self.capacity), dtype=np.uint16)
        self.lock = threading.Lock()
        self.total = self.skipped = 0

    def append(self, codes, skipped):
        with self.lock:
            n = codes.shape[1]
            pos = self.total % self.capacity
            size = min(n, self.capacity - pos)
            self.buffer[:, pos:pos + size] = codes[:, :size]
            self.buffer[:, :n - size] = codes[:, size:]
            self.total += n
            self.skipped = skipped

    def snapshot(self, seconds):
        with self.lock:
            size = min(self.total, self.capacity, math.ceil(seconds * self.rate))
            first = self.total - size
            pos = first % self.capacity
            if pos + size <= self.capacity:
                data = self.buffer[:, pos:pos + size].copy()
            else:
                data = np.concatenate((self.buffer[:, pos:], self.buffer[:, :size + pos - self.capacity]), 1)
        return first, data


class Recorder:
    """Keep formatting and disk latency off the serial thread. Never silently drop data."""

    def __init__(self, path, header, tables):
        self.binary = path.suffix.lower() == ".bin"
        self.period = 1_000_000_000 // int(header["rate_hz"])
        self.delay = header["current_delay_ns"]
        self.values = [[f"{x:.6f}" for x in row] for row in tables]
        self.pending = queue.Queue(maxsize=256)
        self.error = None
        self.file = path.open("xb")
        try:
            with Path(str(path) + ".json").open("x", encoding="utf-8") as meta:
                json.dump(header, meta, indent=2)
            if not self.binary:
                self.file.write(b"voltage_time_s,voltage_V,current_time_s,current_A,voltage_raw,current_raw\n")
        except Exception:
            self.file.close()
            raise
        self.thread = threading.Thread(target=self.write_loop, name="file writer")
        self.thread.start()

    def submit(self, raw, codes):
        if self.error:
            raise self.error
        try:
            self.pending.put_nowait(raw if self.binary else codes)
        except queue.Full:
            raise OSError("Disk writer fell behind. Try a local .bin file.") from None

    def write_loop(self):
        try:
            with self.file as output:
                ns = 0
                volts, amps = self.values
                while (block := self.pending.get()) is not None:
                    if self.binary:
                        output.write(block)
                        continue
                    rows = []
                    for v, i in zip(*block.tolist()):
                        rows.append(f"{ns / 1e9:.9f},{volts[v]},{(ns + self.delay) / 1e9:.9f},"
                                    f"{amps[i]},{v},{i}\n")
                        ns += self.period
                    output.write("".join(rows).encode("ascii"))
        except Exception as exc:
            self.error = exc

    def close(self):
        while self.thread.is_alive():
            try:
                self.pending.put(None, timeout=.1)
                break
            except queue.Full:
                continue
        self.thread.join()
        if self.error:
            raise self.error


class Capture(C.QThread):
    ready = C.Signal(object)
    failed = C.Signal(str)

    def __init__(self, args):
        super().__init__()
        self.args = args
        self.stop = threading.Event()

    def run(self):
        try:
            args = self.args
            if args.log:
                for path in (args.log, Path(str(args.log) + ".json")):
                    if path.exists() or not path.parent.is_dir():
                        raise OSError(f"Choose a new file in an existing folder: {path}")
            if args.fake:
                self.receive(DEMO, None)
                return
            import serial
            with serial.Serial(args.port, 115200, timeout=.05, write_timeout=1) as port:
                # On Windows request room for scheduler jitter at up to 800 kB/s.
                if hasattr(port, "set_buffer_size"):
                    try:
                        port.set_buffer_size(rx_size=256 * 1024)
                    except OSError:
                        pass  # Some CDC drivers manage their own buffers.
                port.dtr = True
                if args.attach:
                    header = json.loads(args.attach.read_text(encoding="utf-8"))
                else:
                    header = start_stream(port, self.stop, args.sample_rate)
                self.receive(header, port)
        except InterruptedError:
            if not self.stop.is_set():
                self.failed.emit("Serial read interrupted")
        except Exception as exc:
            self.failed.emit(str(exc))

    def receive(self, header, port):
        history = History(header)
        decoder = Decoder()
        log = Recorder(self.args.log, header, history.tables) if self.args.log else None
        try:
            self.ready.emit(history)
            # Fill an unlogged demo immediately. Logged demos start at sample zero.
            initial = 0 if port or log else int(DEFAULT_SPAN * history.rate)
            start = last_pair = time.monotonic()
            while not self.stop.is_set():
                if port:
                    chunk = port.read(4096)
                else:
                    due = initial + int((time.monotonic() - start) * history.rate) - history.total
                    if due < 512:
                        self.stop.wait(.01)
                        continue
                    chunk = simulated(history.total, min(8192, due))
                codes = decoder.feed(chunk)
                if log and chunk:
                    log.submit(chunk, codes)
                history.append(codes, decoder.skipped)
                if codes.shape[1]:
                    last_pair = time.monotonic()
                elif time.monotonic() - last_pair > 5:
                    raise TimeoutError("No valid samples for five seconds. Check the USB connection.")
        finally:
            if log:
                log.close()


# Chart geometry and rendering

BG, PANEL, GRID = "#0c1119", "#111a26", "#243143"
WHITE, MUTED, GREEN = "#ecf2fc", "#9aaec5", "#54dfaf"
COLORS = ("#ffcc66", "#55d6ff")


def envelope(values, width):
    """Keep both extrema in acquisition order for each screen column."""
    n = len(values)
    if n <= 2 * width:
        return np.arange(n)
    step = math.ceil(n / width)
    full = n // step * step
    groups = values[:full].reshape(-1, step)
    base = np.arange(0, full, step)
    lo = base + groups.argmin(axis=1)
    hi = base + groups.argmax(axis=1)
    indices = np.column_stack((np.minimum(lo, hi), np.maximum(lo, hi))).ravel()
    if full < n:
        tail = values[full:]
        indices = np.r_[indices, full + np.sort([tail.argmin(), tail.argmax()])]
    return np.r_[0, indices, n - 1]


def nice_step(minimum):
    unit = 10 ** math.floor(math.log10(minimum))
    return next(m * unit for m in (1, 2, 2.5, 5, 10) if m * unit >= minimum)


def scale(values, divisions):
    low, high = values.min(), values.max()
    # Leave at least one division spare so snapping the lower bound to
    # the grid can never crop either extreme, even in a short window.
    step = nice_step(max(.01, (high - low) / (divisions - 1)))
    height = step * divisions
    start = max(0, round(((low + high - height) / 2) / step) * step)
    return start, height


def duration(seconds):
    if seconds >= 1:
        return f"{seconds:.4g} s"
    if seconds >= .001:
        return f"{seconds * 1e3:.4g} ms"
    return f"{seconds * 1e6:.4g} µs"


def label(p, x, y, text, color=MUTED, size=13, align="left", bold=False):
    font = G.QFont("Segoe UI")
    font.setPixelSize(size)
    font.setBold(bold)
    p.setFont(font)
    p.setPen(G.QColor(color))
    metrics = p.fontMetrics()
    offset = {"left": 0, "center": .5, "right": 1}[align] * metrics.horizontalAdvance(text)
    p.drawText(C.QPointF(x - offset, y + (metrics.ascent() - metrics.descent()) / 2), text)


class Plot(W.QWidget):
    changed = C.Signal()

    def __init__(self):
        super().__init__()
        self.setMinimumSize(780, 340)
        self.setMouseTracking(True)
        self.history = None
        self.frozen = None
        self.stopped = False
        self.span = DEFAULT_SPAN
        self.left = 0
        self.hover = self.drag = None
        self.source = "Waiting for data"
        self.setCursor(C.Qt.CursorShape.CrossCursor)

    def area(self):
        return C.QRectF(86, 85, self.width() - 172, self.height() - 141)

    def freeze(self):
        if self.frozen is None and self.history and self.history.total:
            self.frozen = self.history.snapshot(HISTORY)
            first, data = self.frozen
            self.left = max(0, (first + data.shape[1]) / self.history.rate - self.span)
            self.changed.emit()
            self.update()

    def follow(self):
        if not self.stopped:
            self.frozen = None
        self.changed.emit()
        self.update()

    def move_to(self, left):
        first, data = self.frozen
        last = (first + data.shape[1]) / self.history.rate
        self.left = max(first / self.history.rate, min(left, last - self.span))
        self.update()

    def zoom(self, factor, anchor=.5):
        if not self.history:
            return
        previous = self.span
        self.span = min(HISTORY, max(20 / self.history.rate, previous * factor))
        if self.frozen is not None:
            self.move_to(self.left + (previous - self.span) * anchor)
        self.changed.emit()
        self.update()

    def reset(self):
        self.span = DEFAULT_SPAN
        if self.stopped and self.frozen is not None:
            self.move_to(self.history.total / self.history.rate - self.span)
        else:
            self.follow()
        self.changed.emit()
        self.update()

    def wheelEvent(self, event):
        box = self.area()
        if self.history and self.history.total and box.contains(event.position()):
            self.freeze()
            self.zoom(2 ** (-event.angleDelta().y() / 240), (event.position().x() - box.left()) / box.width())
            event.accept()

    def mousePressEvent(self, event):
        if (self.history and self.history.total and event.button() == C.Qt.MouseButton.LeftButton
                and self.area().contains(event.position())):
            self.freeze()
            self.drag = (event.position().x(), self.left)
            self.setCursor(C.Qt.CursorShape.ClosedHandCursor)

    def mouseReleaseEvent(self, event):
        self.drag = None
        self.setCursor(C.Qt.CursorShape.CrossCursor)

    def mouseDoubleClickEvent(self, event):
        self.drag = None
        self.reset()

    def mouseMoveEvent(self, event):
        pos = event.position()
        if self.drag is not None and self.frozen is not None:
            x, left = self.drag
            self.move_to(left + (x - pos.x()) * self.span / self.area().width())
        self.hover = pos.x() if self.area().contains(pos) else None
        self.update()

    def leaveEvent(self, event):
        self.hover = None
        self.update()

    def paintEvent(self, event):
        p = G.QPainter(self)
        try:
            self.draw(p)
        finally:
            p.end()

    def draw(self, p):
        p.fillRect(self.rect(), G.QColor(PANEL))
        box = self.area()
        p.fillRect(box, G.QColor(BG))
        h = self.history
        if h is None or not h.total:
            label(p, self.width() / 2, self.height() / 2, "Waiting for samples…", size=17, align="center")
            return
        if self.frozen is None:
            first, data = h.snapshot(self.span)
            self.left = first / h.rate
        else:
            origin, all_data = self.frozen
            first = max(origin, round(self.left * h.rate))
            offset = first - origin
            data = all_data[:, offset:offset + math.ceil(self.span * h.rate)]
        if not data.size:
            return

        sx = box.width() / self.span
        start_x = box.left() + (first / h.rate - self.left) * sx
        divisions = max(4, min(10, int(box.height() / 60)))
        p.setPen(G.QColor(GRID))
        for j in range(divisions + 1):
            y = box.bottom() - j * box.height() / divisions
            p.drawLine(C.QLineF(box.left(), y, box.right(), y))
        step = nice_step(self.span / max(2, int(box.width() / 110)))
        digits = max(0, math.ceil(-math.log10(step)) + 1)
        for j in range(math.ceil(self.left / step), math.floor((self.left + self.span) / step) + 1):
            x = box.left() + (j * step - self.left) * sx
            p.setPen(G.QColor(GRID))
            p.drawLine(C.QLineF(x, box.top(), x, box.bottom()))
            label(p, x, box.bottom() + 17, f"{j * step:.{digits}f}", align="center")

        index = data.shape[1] - 1
        cursor = self.hover is not None and start_x <= self.hover <= start_x + index * sx / h.rate
        if cursor:
            index = round((self.hover - start_x) * h.rate / sx)
            p.setPen(G.QPen(G.QColor(MUTED), 1, C.Qt.PenStyle.DashLine))
            p.drawLine(C.QLineF(self.hover, box.top(), self.hover, box.bottom()))
        center = self.width() / 2
        label(p, center, 27, self.source, WHITE, 14, "center", True)
        mode = "Cursor" if cursor else "Window"
        detail = f"{(first + index) / h.rate:.6f} s" if cursor else duration(self.span)
        label(p, center, 51, f"{mode}   {detail}", align="center")
        label(p, center, box.bottom() + 39, "Sample time (s)", align="center")

        for ch, color in enumerate(COLORS):
            indices = envelope(data[ch], int(box.width()))
            values = h.tables[ch, data[ch, indices]]
            low, height = scale(values, divisions)
            sy = box.height() / height
            label_x = box.right() + 12 if ch else box.left() - 12
            for j in range(divisions + 1):
                value = low + j * height / divisions
                y = box.bottom() - j * box.height() / divisions
                label(p, label_x, y, f"{value:.6g}", color, 13, "left" if ch else "right")
            value = h.tables[ch, data[ch, index]]
            x = box.right() if ch else box.left()
            align = "right" if ch else "left"
            title = "CURRENT" if ch else "VOLTAGE"
            label(p, x, 20, f"{title} ({h.sources[ch]})", color, 12, align, True)
            label(p, x, 49, f"{value:.3f} {'A' if ch else 'V'}", color, 27, align, True)
            delay = h.delay if ch else 0
            xs = start_x + (indices / h.rate + delay) * sx
            ys = box.bottom() - (values - low) * sy
            p.save()
            p.setClipRect(box)
            p.setRenderHint(G.QPainter.RenderHint.Antialiasing)
            p.setPen(G.QPen(G.QColor(color), 1.65))
            p.drawPolyline(G.QPolygonF([C.QPointF(x, y) for x, y in zip(xs, ys)]))
            if cursor:
                p.setBrush(G.QColor(BG))
                p.drawEllipse(C.QPointF(start_x + (index / h.rate + delay) * sx,
                                        box.bottom() - (value - low) * sy), 4, 4)
            p.restore()


class Window(W.QWidget):
    def __init__(self, args):
        super().__init__()
        self.args = args
        self.setWindowTitle("WM150  •  USB stream monitor")
        self.resize(1160, 720)
        self.setStyleSheet(f"""
            QWidget {{ background: {BG}; color: {WHITE}; font: 14px 'Segoe UI'; }}
            QLabel#brand {{ font-size: 21px; font-weight: 700; }}
            QLabel#status {{ font-weight: 600; color: {GREEN}; }}
            QLabel#hint {{ color: {MUTED}; font-size: 13px; }}
            QPushButton {{ background: #1a2637; border: 1px solid #304158;
                           border-radius: 6px; padding: 7px 14px; font-weight: 600; }}
            QPushButton:hover {{ background: #293951; border-color: #556e8c; }}
            QPushButton:pressed {{ background: #0e1522; }}
            QPushButton#stop {{ color: #ff989d; }}
            QPushButton:disabled, QPushButton#stop:disabled {{ color: #65758b; }}
            QToolTip {{ padding: 4px; color: {WHITE}; background: {PANEL}; }}
        """)
        layout = W.QVBoxLayout(self)
        layout.setContentsMargins(20, 16, 20, 14)
        layout.setSpacing(14)
        bar = W.QHBoxLayout()
        layout.addLayout(bar)
        self.plot = Plot()
        layout.addWidget(self.plot, 1)
        footer = W.QHBoxLayout()
        layout.addLayout(footer)

        def title(row, text, style):
            widget = W.QLabel(text)
            widget.setObjectName(style)
            widget.setTextFormat(C.Qt.TextFormat.PlainText)
            row.addWidget(widget)
            return widget

        def button(text, action, hint, key=None):
            b = W.QPushButton(text)
            b.clicked.connect(action)
            b.setToolTip(hint)
            if key:
                b.setShortcut(G.QKeySequence(key))
            bar.addWidget(b)
            return b

        title(bar, "WM150", "brand")
        bar.addSpacing(8)
        self.status = title(bar, "Connecting…", "status")
        bar.addStretch()
        button("−", lambda: self.plot.zoom(2), "Zoom out", "-")
        button("+", lambda: self.plot.zoom(.5), "Zoom in", "+")
        button("Reset 10 s", self.plot.reset, "Restore the 10-second view (Home)", "Home")
        bar.addSpacing(10)
        self.pause = button("Pause view", self.toggle, "Freeze or return to live data (Space)", "Space")
        self.stop = button("Stop", self.stop_capture, "End PC capture and logging. The meter holds PWM until reset.")
        self.stop.setObjectName("stop")
        self.save = button("Save image", self.save_image, "Export the current plot as PNG (Ctrl+S)", "Ctrl+S")
        self.stats = title(footer, "", "hint")
        footer.addStretch()
        self.hint = title(footer, "Wheel to zoom   ·   Drag to pan   ·   Double-click to reset", "hint")
        self.capture = Capture(args)
        self.capture.ready.connect(self.ready)
        self.capture.failed.connect(self.error)
        self.capture.finished.connect(self.finished)
        self.plot.changed.connect(self.controls)
        self.timer = C.QTimer(self)
        self.timer.timeout.connect(self.refresh)
        self.timer.start(50)
        self.controls()
        self.capture.start()

    def ready(self, history):
        self.plot.history = history
        device = "Simulated" if self.args.fake else self.args.port
        self.plot.source = f"{device}   ·   {history.rate // 1000} kHz"
        self.controls()

    def refresh(self):
        h = self.plot.history
        if h:
            msg = f"{h.total:,} pairs   ·   {h.total / h.rate:,.2f} s"
            if h.skipped:
                msg += f"   ·   {h.skipped:,} discarded bytes"
            if self.args.log:
                msg += f"   ·   {'Log' if self.plot.stopped else 'Recording'}: {self.args.log.name}"
            self.stats.setText(msg)
            self.controls()
            if self.plot.frozen is None:
                self.plot.update()

    def controls(self):
        h = self.plot.history
        ready = bool(h and h.total)
        self.save.setEnabled(ready)
        self.pause.setEnabled(ready and not self.plot.stopped)
        self.stop.setEnabled(not self.capture.stop.is_set() and not self.plot.stopped)
        frozen = self.plot.frozen is not None
        self.pause.setText("Resume live" if frozen and not self.plot.stopped else "Pause view")
        if self.plot.stopped:
            self.status.setText("Stopped")
        elif self.capture.stop.is_set():
            self.status.setText("Stopping…")
        elif ready:
            self.status.setText("View paused" if frozen else "●  Live")

    def toggle(self):
        if self.plot.frozen is None:
            self.plot.freeze()
        else:
            self.plot.follow()

    def stop_capture(self):
        self.capture.stop.set()
        self.controls()

    def finished(self):
        self.timer.stop()
        self.plot.stopped = True
        if self.plot.frozen is not None:
            # Keep the inspected interval if still available and make the
            # samples recorded while paused reachable by panning right.
            self.plot.frozen = self.plot.history.snapshot(HISTORY)
            self.plot.move_to(self.plot.left)
        else:
            self.plot.freeze()
        self.refresh()
        self.controls()
        if not self.args.fake:
            self.hint.setText("Reset the meter to exit PC STREAM MODE and release PWM hold.")

    def error(self, message):
        W.QMessageBox.warning(self, "Capture interrupted", message)

    def save_image(self):
        # Snapshot before opening the dialog so the selected instant is preserved.
        image = self.plot.grab()
        filename = time.strftime("wm150-%Y%m%d-%H%M%S.png")
        path, _ = W.QFileDialog.getSaveFileName(self, "Save image", filename, "PNG image (*.png)")
        if path and not image.save(path, "PNG"):
            self.error(f"Could not write {path}")

    def closeEvent(self, event):
        self.capture.stop.set()
        self.capture.wait()
        event.accept()


def arguments(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
        epilog="Check the servo before starting. Stop ends PC capture only. Reset the meter to release PWM hold.")
    parser.add_argument("port", nargs="?", help="COM5 or /dev/ttyACM0 (default: detect 28E9:018A)")
    parser.add_argument("-p", "--port", dest="explicit", metavar="PORT", help="alternative to the positional port")
    parser.add_argument("-l", "--log", type=Path, help="new CSV or .bin file plus .json metadata")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--sample-rate", type=int, choices=SAMPLE_RATES,
                       help="request a pair rate in Hz (omit for the firmware default)")
    group.add_argument("--fake", action="store_true", help="simulate a pulsed load without USB")
    group.add_argument("--attach", type=Path, metavar="HEADER.json",
                       help="join a running stream using its previously saved header")
    args = parser.parse_args(argv)
    if args.port and args.explicit:
        parser.error("Specify the port only once")
    args.port = args.port or args.explicit
    if args.fake and args.port:
        parser.error("--fake does not use a port")
    if not args.fake:
        try:
            from serial.tools import list_ports
            if not args.port:
                args.port = autodetect(list_ports.comports())
        except ImportError:
            parser.error("Install pySerial with python -m pip install pyserial")
        except ValueError as exc:
            parser.error(str(exc))
    return args


def main():
    args = arguments()
    app = W.QApplication([sys.argv[0]])
    window = Window(args)
    window.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
