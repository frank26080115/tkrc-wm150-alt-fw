"""Offline BIN/HEX merger tests with synthetic WM150 vectors and a v4 stamp."""

import itertools
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from tools import binary_fw_file_merge as merge
from bootloader.py_tool import fw_update as fw


class MergeTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.loader = bytearray(0x110)
        struct.pack_into("<II", self.loader, 0, fw.RAM_END, merge.BOOT_BASE + 0x105)
        self.app = bytearray(0x7011)  # Cross 0x08010000 and end with a short record.
        struct.pack_into("<II", self.app, 0, fw.RAM_END, fw.APP_BASE + 0x119)
        fw.HEADER.pack_into(self.app, fw.HEADER_OFFSET, fw.MAGIC, fw.TARGET, len(self.app), 0)
        struct.pack_into("<I", self.app, 0x110, fw.image_crc(self.app))

    def test_mixed_inputs(self):
        for name, base, image in (("loader", merge.BOOT_BASE, self.loader), ("app", fw.APP_BASE, self.app)):
            (self.root / f"{name}.bin").write_bytes(image)
            records = list(merge.hex_records([(base, image)]))
            records.insert(-1, merge.record(5, 0, image[4:8][::-1]))
            (self.root / f"{name}.hex").write_bytes("".join(records).encode("ascii"))
        output = self.root / "combined image.hex"
        for boot, app in itertools.product(("bin", "hex"), repeat=2):
            with self.subTest(boot=boot, app=app):
                subprocess.run([sys.executable, "-B", merge.__file__, "-b", f"loader.{boot}",
                                "-a", f"app.{app}", "-o", output], cwd=self.root, check=True,
                               stdout=subprocess.DEVNULL)
                self.assertEqual(output.read_bytes(), "".join(merge.hex_records([
                    (merge.BOOT_BASE, self.loader), (fw.APP_BASE, self.app)
                ])).encode("ascii"))

    def test_malformed_hex(self):
        path = self.root / "bad.hex"
        bank = ":020000040800F2\n"
        first = ":020000000050AE\n"
        eof = ":00000001FF\n"
        for records in (bank + first, bank + first + eof + first, bank + first + first + eof,
                        bank + first.replace("AE", "AF") + eof, bank + ":0100010000FE\n" + eof,
                        bank + merge.record(0, 0x3400, b"x") + eof, ":02000004XYZ123\n" + eof):
            with self.subTest(records=records):
                path.write_text(records, encoding="ascii")
                with self.assertRaises(ValueError):
                    merge.read_image(path, merge.BOOT_BASE, merge.BOOT_END)

    def test_hex_does_not_bypass_hid_validation(self):
        path = self.root / "app.hex"
        self.app[-1] ^= 1
        path.write_bytes("".join(merge.hex_records([(fw.APP_BASE, self.app)])).encode("ascii"))
        with self.assertRaisesRegex(ValueError, "CRC32"):
            merge.load_application(path)
        self.app[fw.HEADER_OFFSET] = 0
        path.write_bytes("".join(merge.hex_records([(fw.APP_BASE, self.app)])).encode("ascii"))
        with self.assertRaisesRegex(ValueError, "stamped"):
            merge.load_application(path)
