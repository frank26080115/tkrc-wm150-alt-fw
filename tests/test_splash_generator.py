"""Exercise the optional Pillow-based conversion separately from the firmware build."""

import contextlib
import io
import json
from pathlib import Path
import struct
import tempfile
import unittest

from PIL import Image

from tools import splash_generator as gen


class SplashGeneratorTests(unittest.TestCase):
    def test_factory_collection(self):
        modes, distance = gen.read_modes(gen.ROOT / "art/splash", size="160x120")
        with tempfile.TemporaryDirectory() as directory, contextlib.redirect_stdout(io.StringIO()):
            root = Path(directory)
            gen.generate(modes, root, distance, factory=True)
            source = Path("src/data/factory/splash_data.c")
            self.assertEqual((root / source).read_text(), (gen.ROOT / source).read_text())
            self.assertFalse((root / "src/data/splash_data.c").exists())
            self.assertFalse((root / "inc").exists())

    def test_boot_art(self):
        # Regeneration must not write to the application collection.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "art").mkdir()
            (root / "bootloader/Src").mkdir(parents=True)
            source = root / "art/boot.png"
            source.write_bytes((gen.ROOT / "art/boot.png").read_bytes())
            with contextlib.redirect_stdout(io.StringIO()):
                gen.generate_boot(root)
            output = Path("bootloader/Src/boot_art.c")
            self.assertEqual((root / output).read_text(), (gen.ROOT / output).read_text())
            self.assertFalse((root / "src").exists())

            # A solid icon makes both edges and the exact margins observable.
            Image.new("RGB", (80, 80), "white").save(source)
            record = gen.encode_image(source, 1, 8, distance=48, upscale=False)
            _, width, height, bits, black, white = struct.unpack_from("<IHBBHH", record)
            self.assertEqual((width, height, bits, black, white), (320, 240, 3, 0, 0xffff))
            pixels = []
            for run in record[24:]:
                pixels.extend([run & 7] * (1 + (run >> 3)))
            border = [0] * (320 * 80)
            row = [0] * 120 + [1] * 80 + [0] * 120
            self.assertEqual(pixels, border + row * 80 + border)

    def test_run_limits(self):
        for colors, limit in ((4, 64), (8, 32)):
            indices = [colors - 1] * (limit + 1) + [0, 0]
            self.assertEqual(gen.encode_runs(indices, colors), bytes([255, colors - 1, colors]))

    def test_histogram_and_mapping(self):
        # The last shade of red falls outside the palette. Its closest
        # entry is red, so it extends the preceding run.
        record = gen.encode_pixels([0, 0, 0xffff, 0x07e0, 0xf800, 0xf000], 4)
        self.assertEqual(struct.unpack_from("<IHBB4H", record),
                         (20, 320, 240, 2, 0, 0xffff, 0x07e0, 0xf800))
        self.assertEqual(record[16:], bytes([4, 1, 2, 7]))

    def test_keep_distinct_accents(self):
        # The two common reds differ by one green step. With separation
        # enabled the fourth entry is available for the yellow lightning.
        pixels = [0, 0xf800, 0xf820, 0xffff, 0xffe0]
        exact = gen.encode_pixels(pixels, 4)
        distinct = gen.encode_pixels(pixels, 4, distance=48)
        self.assertEqual(struct.unpack_from("<4H", exact, 8), tuple(pixels[:4]))
        self.assertEqual(struct.unpack_from("<4H", distinct, 8), (0, 0xf800, 0xffff, 0xffe0))

    def test_rgb565_before_histogram(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "stripes.png"
            image = Image.new("RGB", (320, 240), "blue")
            image.paste((248, 0, 0), (120, 0, 220, 240))
            image.paste((255, 0, 0), (220, 0, 320, 240))
            image.save(path)
            record = gen.encode_image(path, 1, 8)
            self.assertEqual(struct.unpack_from("<8H", record, 8), (0xf800, 31, 0, 0, 0, 0, 0, 0))

    def test_fit_and_alpha(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "square.png"
            Image.new("RGBA", (10, 10), (255, 0, 0, 128)).save(path)
            for scale, colors in ((1, 8), (1, 4), (2, 8), (2, 4)):
                record = gen.encode_image(path, scale, colors)
                size, w, h, bits, red, black = struct.unpack_from("<IHBBHH", record)
                self.assertEqual((w, h, 1 << bits), (320 // scale, 240 // scale, colors))
                self.assertEqual((size, red, black), (len(record), 0x8000, 0))
                pixels = []
                for run in record[8 + 2 * colors:]:
                    pixels.extend([run % colors] * (1 + run // colors))
                margin = [1] * (40 // scale)
                row = margin + [0] * (240 // scale) + margin
                self.assertEqual(pixels, row * (240 // scale))

    def test_custom_directory_and_report(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            art = root / "custom art"
            art.mkdir()
            (art / "ignore.txt").touch()
            Image.new("RGB", (640, 240), "white").save(art / "sample.PNG")
            modes, distance = gen.read_modes(art)
            self.assertEqual(modes, {art / "sample.PNG": (1, 8)})
            self.assertEqual(distance, 0)
            Image.new("RGB", (320, 240), "red").save(art / "small.png")
            config = {"colors": 4, "min_color_distance": 48,
                      "images": {"small.png": {"colors": 8, "size": "160x120"}}}
            manifest = art / "splash.json"
            manifest.write_text(json.dumps(config), encoding="utf-8")
            modes, distance = gen.read_modes(art)
            self.assertEqual(distance, 48)
            self.assertEqual(modes, {art / "sample.PNG": (1, 4), art / "small.png": (2, 8)})
            self.assertEqual(gen.read_modes(art, colors=4)[0][art / "small.png"], (2, 4))
            self.assertEqual(gen.read_modes(art, size="320x240")[0][art / "small.png"], (1, 8))
            with contextlib.redirect_stdout(io.StringIO()) as log:
                gen.generate(modes, root, distance)
                source = root / "src/data/splash_data.c"
                before = source.read_bytes()
                self.assertIn(b"320x240, 4 colors", before)
                self.assertIn(b"160x120, 8 colors", before)
                gen.report(modes, distance)
                self.assertEqual(source.read_bytes(), before)
            self.assertIn("320x240/8", log.getvalue())
            self.assertIn("160x120/4", log.getvalue())
            self.assertIn("Selected", log.getvalue())
            manifest.write_text('{"images": {"small.png": {"colors": 6}}}', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "small.png"):
                gen.read_modes(art)
