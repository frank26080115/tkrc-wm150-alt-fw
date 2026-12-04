"""Extract the WM150's indexed splash bitmap and save it as a PNG."""

import argparse
from pathlib import Path
import struct
import zlib


REPO_ROOT = Path(__file__).resolve().parents[1]
UPDATE_PATH = REPO_ROOT / "reverse-engineering" / "mfg-provided-fw-update.upg"
OUTPUT_PATH = REPO_ROOT / "reverse-engineering" / "splash.png"
UPDATE_BASE = 0x08009000
SPLASH_DESCRIPTOR = 0x08016B24


def parse_number(text):
    """Accept decimal values and hexadecimal values prefixed with 0x."""
    return int(text, 16 if text.lower().startswith("0x") else 10)


def read_region(image, offset, length, label):
    if offset < 0 or length < 0 or offset + length > len(image):
        raise ValueError(f"{label} at file offset {offset:#x} exceeds the input bounds")
    return image[offset:offset + length]


def rgb565_palette(entries):
    """Match the LCD's RGB565 quantization, then expand each channel to 8 bits."""
    palette = bytearray()
    for (entry,) in struct.iter_unpack("<I", entries):
        red = (entry >> 3) & 0x1F
        green = (entry >> 10) & 0x3F
        blue = (entry >> 19) & 0x1F
        palette.extend(((red << 3) | (red >> 2),
                        (green << 2) | (green >> 4),
                        (blue << 3) | (blue >> 2)))
    return bytes(palette)


def png_chunk(kind, data):
    return (struct.pack(">I", len(data)) + kind + data
            + struct.pack(">I", zlib.crc32(kind + data)))


def indexed_png(width, height, pixels, palette):
    # PNG color type 3 stores one palette index per pixel at 8-bit depth.
    header = struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0)
    scanlines = b"".join(
        b"\0" + pixels[row:row + width] for row in range(0, len(pixels), width)
    )
    return (b"\x89PNG\r\n\x1a\n"
            + png_chunk(b"IHDR", header)
            + png_chunk(b"PLTE", palette)
            + png_chunk(b"IDAT", zlib.compress(scanlines))
            + png_chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", nargs="?", type=Path, default=UPDATE_PATH)
    parser.add_argument("-o", "--output", type=Path, default=OUTPUT_PATH)
    parser.add_argument("--image-base", type=parse_number, default=UPDATE_BASE,
                        help="flash address corresponding to input file offset zero")
    parser.add_argument("--descriptor-address", type=parse_number, default=SPLASH_DESCRIPTOR,
                        help="flash address of the bitmap descriptor")
    parser.add_argument("--offset", type=parse_number, help="override the pixel file offset")
    parser.add_argument("--length", type=parse_number, help="override the pixel byte count")
    parser.add_argument("--width", type=parse_number, help="override the image width")
    parser.add_argument("--height", type=parse_number, help="override the image height")
    args = parser.parse_args()

    try:
        image = args.firmware.read_bytes()
        descriptor = read_region(image, args.descriptor_address - args.image_base,
                                 16, "bitmap descriptor")
        width, height, stride, depth, pixel_address, palette_descriptor = struct.unpack(
            "<4H2I", descriptor
        )
        if depth != 8 or stride != width:
            raise ValueError("expected a tightly packed 8-bit indexed bitmap")
        width = width if args.width is None else args.width
        height = height if args.height is None else args.height
        pixel_offset = pixel_address - args.image_base if args.offset is None else args.offset
        length = width * height if args.length is None else args.length
        if width <= 0 or height <= 0 or length != width * height:
            raise ValueError("positive dimensions and exactly one pixel byte per pixel are required")
        pixels = read_region(image, pixel_offset, length, "pixels")

        palette_info = read_region(image, palette_descriptor - args.image_base,
                                   12, "palette descriptor")
        color_count, _, palette_address = struct.unpack("<III", palette_info)
        if not 1 <= color_count <= 256 or max(pixels) >= color_count:
            raise ValueError("pixel indices exceed the declared palette")
        entries = read_region(image, palette_address - args.image_base,
                              color_count * 4, "palette")
        args.output.write_bytes(indexed_png(width, height, pixels, rgb565_palette(entries)))
    except (OSError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")

    print(f"Saved {width} x {height} PNG to {args.output}")
    print(f"Pixel file offset {pixel_offset:#x}, length {length:#x}")
    if args.descriptor_address == SPLASH_DESCRIPTOR:
        x = int((320 - width) / 2)
        y = int((240 - height) / 2) - 24
        print(f"lcd_draw_indexed_image({x}, {y}, (ushort *)0x{SPLASH_DESCRIPTOR:08X});")


if __name__ == "__main__":
    main()
