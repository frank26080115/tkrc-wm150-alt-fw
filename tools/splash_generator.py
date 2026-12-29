"""Convert a directory of splash artwork into the WM150's RGB565 run-length records.

Requires Pillow. Run without arguments to use art/splash in this repository.
An optional splash.json selects the resolution and palette for each image.
Without it, images use 320x240 and eight colors.
"""

import argparse
from collections import Counter
import json
from pathlib import Path
import struct

from PIL import Image, ImageOps


ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT = 320, 240
SCALES = {"320x240": 1, "160x120": 2}
PALETTES = (8, 4)
PREFIX = struct.Struct("<IHBB")  # Total bytes, stored width, height, index bits.
EXTENSIONS = {".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp", ".tif", ".tiff"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, nargs="?",
                        help="input image directory (default: art/splash)")
    parser.add_argument("--boot", action="store_true",
                        help="generate only the centered bootloader icon from art/boot.png")
    parser.add_argument("--factory", action="store_true",
                        help="generate only the 160x120 splash collection for the factory update")
    parser.add_argument("--size", choices=SCALES,
                        help="override splash.json resolution for every image")
    parser.add_argument("--colors", type=int, choices=PALETTES,
                        help="override splash.json palette size for every image")
    parser.add_argument("--report", action="store_true",
                        help="compare record sizes for all four modes without writing files")
    args = parser.parse_args()
    try:
        if args.boot:
            if args.directory or args.size or args.colors or args.report or args.factory:
                parser.error("--boot runs separately from the application splash options")
            generate_boot(ROOT)
            return
        if args.factory and args.size:
            parser.error("--factory already selects 160x120")
        size = "160x120" if args.factory else args.size
        modes, distance = read_modes(args.directory or ROOT / "art" / "splash", size, args.colors)
        if args.report:
            report(modes, distance)
        else:
            generate(modes, ROOT, distance, factory=args.factory)
    except (OSError, ValueError, Image.DecompressionBombError) as exc:
        parser.error(str(exc))


def image_paths(directory):
    return sorted((p for p in directory.iterdir()
                   if p.is_file() and p.suffix.lower() in EXTENSIONS),
                  key=lambda p: (p.name.casefold(), p.name))


def read_modes(directory, size=None, colors=None):
    """Command-line values override individual image settings and directory defaults."""
    paths = image_paths(directory)
    manifest = directory / "splash.json"
    config = json.loads(manifest.read_text(encoding="utf-8-sig")) if manifest.exists() else {}
    if not isinstance(config, dict) or config.keys() - {"size", "colors", "images", "min_color_distance"}:
        raise ValueError("splash.json expects size, colors, images or min_color_distance")
    images = config.get("images", {})
    if not isinstance(images, dict):
        raise ValueError("splash.json images must be keyed by filename")
    missing = images.keys() - {path.name for path in paths}
    if missing:
        raise ValueError(f"Unknown splash image in splash.json: {sorted(missing)[0]}")
    distance = config.get("min_color_distance", 0)
    if type(distance) is not int or not 0 <= distance <= 255:
        raise ValueError("min_color_distance must be an integer from 0 to 255")

    modes = {}
    for path in paths:
        overrides = images.get(path.name, {})
        if not isinstance(overrides, dict) or overrides.keys() - {"size", "colors"}:
            raise ValueError(f"{path.name}: expected size or colors in splash.json")
        resolution = size or overrides.get("size", config.get("size", "320x240"))
        entries = colors or overrides.get("colors", config.get("colors", 8))
        if not isinstance(resolution, str) or resolution not in SCALES:
            raise ValueError(f"{path.name}: size must be 320x240 or 160x120")
        if type(entries) is not int or entries not in PALETTES:
            raise ValueError(f"{path.name}: colors must be 4 or 8")
        modes[path] = (SCALES[resolution], entries)
    return modes, distance


def report(modes, distance):
    choices = [(scale, colors) for scale in SCALES.values() for colors in PALETTES]
    totals = [0] * (len(choices) + 1)
    labels = [f"{WIDTH//s}x{HEIGHT//s}/{c}" for s, c in choices] + ["Selected"]
    print("Record bytes".ljust(24), *(label.rjust(12) for label in labels), "  Mode")
    for path, selected in modes.items():
        sizes = [len(encode_image(path, scale, colors, distance)) for scale, colors in choices]
        selected_index = choices.index(selected)
        sizes.append(sizes[selected_index])
        totals = [a + b for a, b in zip(totals, sizes)]
        print(path.name.ljust(24), *(f"{n:12,}" for n in sizes), " ", labels[selected_index])
    print("Total".ljust(24), *(f"{n:12,}" for n in totals))


def generate(modes, root, distance, *, factory=False):
    records = []
    for path, (scale, colors) in modes.items():
        record = encode_image(path, scale, colors, distance)
        records.append((path.name, record))
        print(f"{path.name}: {WIDTH//scale}x{HEIGHT//scale}, {colors} colors, {len(record):,} bytes")

    # Finish all conversions before replacing either file. A bad image must
    # leave the previous buildable collection intact.
    source = render_source(records)
    outputs = [("src/data/factory/splash_data.c", source)] if factory else [
        ("inc/data/splash_data.h", render_header()), ("src/data/splash_data.c", source)]
    for relative, text in outputs:
        output = root / relative
        output.parent.mkdir(parents=True, exist_ok=True)
        content = text.encode("ascii")
        if not output.exists() or output.read_bytes() != content:
            output.write_bytes(content)
    print(f"{len(records)} images, {sum(len(data) for _, data in records):,} record bytes")


def generate_boot(root):
    """Keep the icon at native size and preserve the white arrow in the palette."""
    path = root / "art/boot.png"
    record = encode_image(path, 1, 8, distance=48, upscale=False)
    output = root / "bootloader/Src/boot_art.c"
    content = render_source([(path.name, record)]).encode("ascii")
    if not output.exists() or output.read_bytes() != content:
        output.write_bytes(content)
    print(f"{path.name}: centered on {WIDTH}x{HEIGHT}, 8 colors, {len(record):,} bytes")


def encode_image(path, scale, colors, distance=0, *, upscale=True):
    with Image.open(path) as source:
        image = ImageOps.exif_transpose(source).convert("RGBA")
    width, height = WIDTH // scale, HEIGHT // scale
    ratio = min(width / image.width, height / image.height)
    if not upscale:
        ratio = min(1, ratio)
    size = (max(1, round(image.width * ratio)), max(1, round(image.height * ratio)))
    if size != image.size:
        image = image.resize(size, Image.Resampling.LANCZOS)
    canvas = Image.new("RGB", (width, height), "black")
    canvas.paste(image, ((width - image.width) // 2, (height - image.height) // 2), image)
    pixels = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
              for r, g, b in canvas.getdata()]
    return encode_pixels(pixels, colors, scale, distance)


def encode_pixels(pixels, palette_size, scale=1, distance=0):
    """Choose the most frequent RGB565 words, then map each distinct word once."""
    histogram = Counter(pixels)
    # Equal frequencies retain the first occurrence in display order.
    palette, colors = [], []
    for word, _ in histogram.most_common():
        rgb = expand_rgb(word)
        # Optional separation keeps minor variations of one dominant shade
        # from displacing an accent color in a small palette.
        if distance and any(distance_squared(rgb, other) < distance**2 for other in colors):
            continue
        palette.append(word)
        colors.append(rgb)
        if len(palette) == palette_size:
            break
    indices = {word: nearest_color(expand_rgb(word), colors) for word in histogram}
    runs = encode_runs((indices[word] for word in pixels), palette_size)
    palette.extend([0] * (palette_size - len(palette)))
    total = PREFIX.size + 2 * palette_size + len(runs)
    prefix = PREFIX.pack(total, WIDTH // scale, HEIGHT // scale, palette_size.bit_length() - 1)
    return prefix + struct.pack(f"<{palette_size}H", *palette) + runs


def expand_rgb(word):
    # Compare on the same 0..255 scale for all three channels.
    r, g, b = word >> 11, (word >> 5) & 63, word & 31
    return (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)


def nearest_color(rgb, colors):
    return min(range(len(colors)), key=lambda i: distance_squared(rgb, colors[i]))


def distance_squared(a, b):
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2


def encode_runs(indices, palette_size):
    # The palette size is also the step for incrementing the length field.
    # Four entries leave six bits for length minus one, eight leave five.
    runs = bytearray()
    for index in indices:
        if runs and (runs[-1] & (palette_size - 1)) == index and runs[-1] < 256 - palette_size:
            runs[-1] += palette_size
        else:
            runs.append(index)
    return runs


def render_header():
    return f"""/* Generated by tools/splash_generator.py. Each bound comes from the linked array. */
#ifndef WM150_DATA_SPLASH_DATA_H
#define WM150_DATA_SPLASH_DATA_H

#include <stddef.h>
#include <stdint.h>

#define WM_SPLASH_WIDTH   {WIDTH}U
#define WM_SPLASH_HEIGHT  {HEIGHT}U

typedef struct
{{
    /* Record prefix: LE32 length, LE16 width, U8 height, U8 index depth. */
    const uint8_t *bytes;
    size_t size;  /* Independent bound for validating the embedded length. */
}} wm_splash_asset_t;

extern const wm_splash_asset_t wm_splash_images[];
extern const size_t wm_splash_count;

#endif /* WM150_DATA_SPLASH_DATA_H */
"""


def render_source(records):
    lines = ["/* Generated by tools/splash_generator.py. Size, dimensions, depth, RGB565 palette, RLE. */",
             '#include "data/splash_data.h"', ""]
    for index, (name, record) in enumerate(records):
        size, width, height, bits = PREFIX.unpack_from(record)
        lines.append(f"/* {ascii(name)}: {width}x{height}, {1 << bits} colors, {size} bytes */")
        lines.append(f"static const uint8_t splash_{index}[] = {{")
        for start in range(0, len(record), 16):
            lines.append("    " + ", ".join(f"0x{b:02X}" for b in record[start:start + 16]) + ",")
        lines.extend(["};", ""])
    lines.append("const wm_splash_asset_t wm_splash_images[] = {")
    for index in range(len(records)):
        lines.append(f"    {{splash_{index}, sizeof(splash_{index})}},")
    if not records:
        lines.append("    {0},")  # C11 has no empty arrays.
    lines.extend(["};", "", f"const size_t wm_splash_count = {len(records)}U;", ""])
    return "\n".join(lines)


if __name__ == "__main__":
    main()
