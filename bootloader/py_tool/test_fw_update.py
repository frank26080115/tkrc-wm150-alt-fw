"""WM150 v4 image and host protocol tests. No HID device or driver is needed."""

from contextlib import redirect_stderr
import io
from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import Mock, patch
import zlib

if __package__:
    from . import fw_update as fw
else:
    import fw_update as fw


def application(size=1025, stack=0x20005000, reset=0x08009115):
    data = bytearray(b"\x5a" * size)
    struct.pack_into("<II", data, 0, stack, reset)
    struct.pack_into("<4s4sII", data, 0x104, b"WMF1", b"W150", size, 0)
    struct.pack_into("<I", data, 0x110, zlib.crc32(data))
    return bytes(data)


def ack(kind, page=255, session=1):
    return list(struct.pack("<BBBBI", 3, kind, page, 4, session))


class ImageTests(unittest.TestCase):
    def test_size_boundaries_and_vectors(self):
        for size in (0x116, 1025, 57 * 1024, 90 * 1024):
            fw.validate_image(application(size))
        for data in (application(90 * 1024 + 1), application(stack=0x20005008),
                     application(stack=0x20000004), application(reset=0x08009111),
                     application(reset=0x08009114), application(reset=0x08009401)):
            with self.subTest(vectors=data[:8]), self.assertRaises(ValueError):
                fw.validate_image(data)

    def test_bad_files_never_open_device(self):
        image = application()
        damaged = []
        for pos in (0x104, 0x108, 0x10C, 0x110, 0x200):
            damaged.append(image[:pos] + bytes([image[pos] ^ 1]) + image[pos + 1:])
        for data in [b"", image[:-1], image + b"\xff", *damaged]:
            with patch.object(Path, "open", return_value=io.BytesIO(data)), \
                    patch.object(sys, "argv", ["fw_update.py", "app.bin"]), \
                    patch.object(fw, "open_bootloader") as open_device, \
                    redirect_stderr(io.StringIO()):
                self.assertEqual(fw.main(), 1)
                open_device.assert_not_called()


class ProtocolTests(unittest.TestCase):
    def setUp(self):
        self.device = Mock()
        self.device.write.return_value = 64
        output = patch.object(sys, "stdout", io.StringIO())
        output.start()
        self.addCleanup(output.stop)
        random = patch.object(fw.secrets, "randbelow", return_value=0)
        self.random = random.start()
        self.addCleanup(random.stop)

    def test_device_filter(self):
        hid = Mock()
        match = dict(product_string="WM150 HID Bootloader v4", release_number=0x0400, path=b"v4")
        old = dict(match, release_number=0x0300, path=b"old")
        other = dict(match, product_string="STM32", path=b"other")
        with patch.dict(sys.modules, hid=hid):
            hid.enumerate.return_value = [old, other, match]
            fw.open_bootloader()
            hid.enumerate.assert_called_once_with(0x1209, 0xBEBA)
            hid.device.return_value.open_path.assert_called_once_with(b"v4")
            hid.enumerate.return_value = [match, match]
            with self.assertRaises(RuntimeError):
                fw.open_bootloader()
            self.assertEqual(hid.device.call_count, 1)

    def test_exact_reports_across_page_boundary(self):
        image = application(1025)
        self.device.read.side_effect = [ack(1), ack(3, 0), ack(3, 1), ack(2)]
        fw.upload(self.device, image)
        reports = [call.args[0] for call in self.device.write.call_args_list]
        self.assertEqual(len(reports), 22)
        self.assertEqual(self.device.read.call_count, 4)
        for opcode, report in ((1, reports[0]), (2, reports[-1])):
            self.assertEqual(report, struct.pack("<BBBBI", 1, opcode, 4, 0, 1) +
                             image[0x104:0x114] + bytes(40))
        for i, report in enumerate(reports[1:-1]):
            page, chunk = divmod(i, 19)
            offset = 1024 * page + 56 * chunk
            payload = image[offset:min(offset + 56, 1024 * (page + 1))]
            self.assertEqual(report, struct.pack("<BBBBI", 2, page, chunk, len(payload), 1)
                             + payload.ljust(56, b"\xff"))

    def test_interrupted_page_restarts_with_fresh_session(self):
        image = application(1024)
        self.random.side_effect = [0, 1]
        self.device.read.side_effect = [ack(1)]
        self.device.write.side_effect = [64] * 18 + [OSError("disconnected")]
        with self.assertRaisesRegex(OSError, "page 1"):
            fw.upload(self.device, image)
        self.device.write.side_effect = None
        self.device.read.side_effect = [ack(3, 0), ack(1, session=2), ack(3, 0, 2), ack(2, session=2)]
        fw.upload(self.device, image)
        restart = self.device.write.call_args_list[19].args[0]
        self.assertEqual(restart[:8], struct.pack("<BBBBI", 1, 1, 4, 0, 2))
        self.assertEqual(self.device.read.call_count, 5)

    def test_wrong_ack_or_timeout_stops_transfer(self):
        for replies, writes in (([[]], 1), ([[3]], 1), ([ack(2)], 1),
                                ([ack(1), ack(3, 1)], 20), ([ack(1), ack(3, 0), []], 21)):
            device = Mock()
            device.write.return_value = 64
            device.read.side_effect = replies
            with self.subTest(replies=replies):
                with self.assertRaises(OSError):
                    fw.upload(device, application(1024))
                self.assertEqual(device.write.call_count, writes)

    def test_short_write_is_not_retried(self):
        self.device.write.return_value = 63
        with self.assertRaisesRegex(OSError, "HID write"):
            fw.upload(self.device, application())
        self.device.write.assert_called_once()
        self.device.read.assert_not_called()

    def test_stale_acks_do_not_extend_timeout(self):
        self.device.read.return_value = ack(1, session=99)
        with patch.object(fw.time, "monotonic", side_effect=[10, 10, 11, 13]):
            with self.assertRaises(TimeoutError):
                fw.expect_ack(self.device, 1, 1)
        self.assertEqual([call.args for call in self.device.read.call_args_list],
                         [(8, 3000), (8, 2000)])


if __name__ == "__main__":
    unittest.main()
