"""Combine the WM150 HID loader and stamped application into one sparse Intel HEX file.

Each input can independently be a raw BIN or an addressed Intel HEX file.
"""

import argparse
from binascii import unhexlify
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from bootloader.py_tool import fw_update as fw

BOOT_BASE = 0x08000000
BOOT_END = 0x08003400  # 13 KiB, as in bootloader/GD32F103CBT6.ld


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-b", "--bootloader", type=Path, default=ROOT / "bootloader/build/hid_bootloader.bin",
                        help="HID bootloader BIN or HEX (default: bootloader/build/hid_bootloader.bin)")
    parser.add_argument("-a", "--application", "--app", type=Path, default=ROOT / "build/wm150.bin",
                        help="HID application BIN or HEX (default: build/wm150.bin)")
    parser.add_argument("-o", "--output", type=Path, default=ROOT / "build/wm150-combined.hex",
                        help="Intel HEX destination (default: build/wm150-combined.hex)")
    args = parser.parse_args()

    try:
        boot = load_bootloader(args.bootloader)
        app = load_application(args.application)
        if args.output.exists() and any(args.output.samefile(p) for p in (args.bootloader, args.application)):
            raise ValueError("Output would overwrite an input binary")

        images = [(BOOT_BASE, boot), (fw.APP_BASE, app)]
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes("".join(hex_records(images)).encode("ascii"))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))

    print(f"Bootloader   0x{BOOT_BASE:08X}  {len(boot):6,} bytes  {args.bootloader}")
    print(f"Application  0x{fw.APP_BASE:08X}  {len(app):6,} bytes  {args.application}")
    print(f"Wrote {args.output}")


def load_bootloader(path):
    data = read_image(path, BOOT_BASE, BOOT_END)
    if len(data) > BOOT_END - BOOT_BASE:
        raise ValueError("Bootloader exceeds its 13 KiB flash area")
    if len(data) < 65 * 4 + 2:
        raise ValueError("Bootloader is too short for the vector table and reset handler")
    stack, reset = struct.unpack_from("<II", data)
    if not fw.RAM_BASE < stack <= fw.RAM_END or stack % 8:
        raise ValueError(f"Invalid bootloader stack pointer 0x{stack:08X}")
    entry = (reset & ~1) - BOOT_BASE
    if not (reset & 1) or not 65 * 4 <= entry <= len(data) - 2:
        raise ValueError(f"Invalid bootloader reset vector 0x{reset:08X}")
    return data


def load_application(path):
    data = read_image(path, fw.APP_BASE, fw.APP_END)
    if data[fw.HEADER_OFFSET:fw.HEADER_OFFSET + 4] != fw.MAGIC:
        raise ValueError("The HID loader requires a stamped application. Use wm150.bin or wm150.hex, "
                         "not a factory update")
    fw.validate_image(data)
    return data


def read_image(path, base, end):
    if path.suffix.lower() in (".hex", ".ihex"):
        with path.open("rb") as src:
            return read_hex(src, base, end)
    if path.suffix.lower() != ".bin":
        raise ValueError(f"{path}: expected a .bin or .hex file")
    with path.open("rb") as src:
        return src.read(end - base + 1)


def read_hex(src, base, end):
    """Read one linked image, checking absolute addresses before merging."""
    data = bytearray(end - base)
    written = bytearray(len(data))
    upper = size = 0
    eof = False
    for line_number, line in enumerate(src, 1):
        line = line.strip()
        if not line:
            continue
        where = f"{src.name}:{line_number}"
        if eof:
            raise ValueError(f"{where}: unexpected data after EOF")
        if not line.startswith(b":") or not 11 <= len(line) <= 521:
            raise ValueError(f"{where}: invalid Intel HEX record")
        try:
            raw = unhexlify(line[1:])
        except ValueError as exc:
            raise ValueError(f"{where}: invalid hex digits") from exc
        length, offset, kind = struct.unpack_from(">BHB", raw)
        if len(raw) != length + 5 or sum(raw) & 0xFF:
            raise ValueError(f"{where}: incorrect length or checksum")
        payload = raw[4:-1]
        if kind == 0:
            address = upper + offset
            start = address - base
            stop = start + length
            if start < 0 or stop > len(data):
                raise ValueError(f"{where}: address 0x{address:08X} outside image slot")
            if any(written[start:stop]):
                raise ValueError(f"{where}: overlapping data at 0x{address:08X}")
            data[start:stop] = payload
            written[start:stop] = b"\x01" * length
            size = max(size, stop)
        elif offset or length != {1: 0, 2: 2, 3: 4, 4: 2, 5: 4}.get(kind):
            raise ValueError(f"{where}: invalid record type or fields")
        elif kind == 1:
            eof = True
        elif kind in (2, 4):
            upper = int.from_bytes(payload, "big") << (4 if kind == 2 else 16)
        # Types 03 and 05 describe execution, not flash data. The combined
        # image starts via the bootloader's Cortex-M reset vector.

    if not eof:
        raise ValueError(f"{src.name}: missing Intel HEX EOF")
    if not size or not all(written[:size]):
        raise ValueError(f"{src.name}: expected a contiguous image starting at 0x{base:08X}")
    return bytes(data[:size])


def hex_records(images):
    """Emit only populated addresses. Type 04 selects each 64 KiB bank."""
    bank = None
    for address, data in images:
        pos = 0
        while pos < len(data):
            if address >> 16 != bank:
                bank = address >> 16
                yield record(4, 0, bank.to_bytes(2, "big"))
            offset = address & 0xFFFF
            chunk = data[pos:pos + min(16, 0x10000 - offset)]
            yield record(0, offset, chunk)
            pos += len(chunk)
            address += len(chunk)
    yield record(1, 0)  # EOF


def record(kind, offset, payload=b""):
    body = struct.pack(">BHB", len(payload), offset, kind) + payload
    return f":{body.hex().upper()}{(-sum(body)) & 0xFF:02X}\r\n"


if __name__ == "__main__":
    main()
