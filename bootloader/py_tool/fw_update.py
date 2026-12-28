"""Upload a stamped WM150 application .bin through the v4 USB HID bootloader."""

import argparse
from contextlib import closing
from pathlib import Path
import secrets
import struct
import sys
import time
import zlib


VID, PID = 0x1209, 0xBEBA
CDC_ID = (0x28E9, 0x018A)
PRODUCT = "WM150 HID Bootloader v4"
VERSION = 4
APP_BASE, APP_END = 0x08009000, 0x0801F800
RAM_BASE, RAM_END = 0x20000000, 0x20005000
HEADER_OFFSET = 0x104  # Immediately after the 65 interrupt vectors.
HEADER = struct.Struct("<4s4sII")
MAGIC, TARGET = b"WMF1", b"W150"
PAGE_SIZE = 1024
CHUNK_SIZE = 56

# HIDAPI includes the report ID in each numbered report.
COMMAND_ID, DATA_ID, ACK_ID = 1, 2, 3
START, FINISH, PAGE_ACK = 1, 2, 3
COMMAND_PAGE = 0xFF
COMMAND = struct.Struct("<BBBBI16s40x")
DATA = struct.Struct("<BBBBI56s")
ACK = struct.Struct("<BBBBI")
ACK_TIMEOUT_MS = 3000
DISCOVERY_SECONDS = 10


def image_crc(image):
    """CRC32 of the exact file with its own checksum field zeroed."""
    data = bytearray(image)
    struct.pack_into("<I", data, HEADER_OFFSET + HEADER.size - 4, 0)
    return zlib.crc32(data)


def validate_image(image):
    """Raise ValueError if the build stamp, file contents or vectors are invalid."""
    code_start = HEADER_OFFSET + HEADER.size
    if len(image) > APP_END - APP_BASE:
        raise ValueError(f"Application exceeds the {(APP_END - APP_BASE) // 1024} KiB flash area")
    if len(image) < code_start + 2:
        raise ValueError("File is too short for the WM150 header and reset handler")

    magic, target, length, checksum = HEADER.unpack_from(image, HEADER_OFFSET)
    if magic != MAGIC or target != TARGET:
        raise ValueError("Missing WM150 image header or incorrect board. Rebuild the application")
    if length != len(image):
        raise ValueError(f"Header specifies {length} bytes, file contains {len(image)}")
    if checksum != image_crc(image):
        raise ValueError("Application CRC32 does not match the build stamp")

    stack, reset = struct.unpack_from("<II", image)
    if not RAM_BASE < stack <= RAM_END or stack % 8:
        raise ValueError(f"Invalid initial stack pointer 0x{stack:08X}")
    entry = (reset & ~1) - APP_BASE
    if not (reset & 1) or not code_start <= entry <= len(image) - 2:
        raise ValueError(
            f"Invalid reset vector 0x{reset:08X}. Use an application linked at 0x{APP_BASE:08X}"
        )
    if image[entry:entry + 2] == b"\xff\xff":
        raise ValueError("The reset handler starts in erased flash")


def load_image(path):
    """Reject incomplete or mismatched images before opening the device."""
    if path.suffix.lower() != ".bin":
        raise ValueError("Expected a WM150 application .bin file")
    with path.open("rb") as src:
        image = src.read(APP_END - APP_BASE + 1)
    validate_image(image)
    return image


def find_console(ports):
    matches = [p.device for p in ports if (p.vid, p.pid) == CDC_ID]
    if len(matches) > 1:
        raise RuntimeError("Multiple WM150 CDC candidates. Select --port from " + ", ".join(matches))
    return matches[0] if matches else None


def check_console(port):
    # The GD32 example VID/PID is shared. Check for our command before reset.
    # Windows can discard the opening prompt, and the splash lasts two seconds.
    for _ in range(3):
        port.write(b"help bootloader\r")
        reply = port.read_until(b"> ", 256)
        if reply == b"> ":
            reply = port.read_until(b"> ", 256)
        if b" * bootloader\r\n" in reply and b"USB HID loader" in reply:
            return
        if reply:
            break
    raise RuntimeError(
        f"No WM150 bootloader command on {port.port}. Check the port, stop CSV or "
        "reset PC STREAM MODE. For older firmware use manual entry with --hid-only"
    )


def request_bootloader(name):
    import serial

    print(f"Checking WM150 console on {name}...", flush=True)
    with serial.Serial(name, 115200, timeout=1, write_timeout=1) as port:
        check_console(port)
        print(f"Sending bootloader on {name}...", flush=True)
        # Reset disconnects CDC without a reply. HID enumeration confirms entry.
        command = b"bootloader\r"
        if port.write(command) != len(command):
            raise OSError(f"Incomplete bootloader command on {name}")
        # Closing CDC drops DTR and can discard a command still in the RX queue.
        time.sleep(0.1)


def open_bootloader(port=None, hid_only=False):
    try:
        import hid
    except ImportError as exc:
        raise RuntimeError("Install HID support with 'python -m pip install hidapi'") from exc
    if not hasattr(hid, "device") or not hasattr(hid, "enumerate"):
        raise RuntimeError("Expected the 'hidapi' Python package providing hid.device()")

    # Keep direct HID recovery available without pyserial.
    if not hid_only:
        try:
            from serial.tools import list_ports
        except ImportError as exc:
            hint = "Install CLI support with 'python -m pip install pyserial'"
            if port:
                raise RuntimeError(hint) from exc
            print(f"{hint}. Waiting for manual HID entry.", file=sys.stderr)
            hid_only = True

    # The upstream STM32 bootloader shares this VID/PID but writes a different area.
    deadline = time.monotonic() + DISCOVERY_SECONDS
    print("Looking for WM150...", flush=True)
    while True:
        matches = [
            info for info in hid.enumerate(VID, PID)
            if info.get("product_string") == PRODUCT and info.get("release_number") == (VERSION << 8)
        ]
        if len(matches) > 1:
            raise RuntimeError("Multiple WM150 bootloaders found. Connect only the target unit")
        if not hid_only:
            name = port or find_console(list_ports.comports())
            if name:
                # HID v4 has no serial number to correlate with the requested CDC port.
                if matches:
                    raise RuntimeError("WM150 HID already present alongside a CDC target. "
                                       "Disconnect other units or use --hid-only for the active loader")
                request_bootloader(name)
                hid_only = True
                deadline = time.monotonic() + DISCOVERY_SECONDS
                print(f"Waiting up to {DISCOVERY_SECONDS} seconds for {PRODUCT}...", flush=True)
        if matches:
            device = hid.device()
            device.open_path(matches[0]["path"])
            return device
        if time.monotonic() >= deadline:
            raise RuntimeError(f"{PRODUCT} not found. Check boot mode and the USB data cable")
        time.sleep(0.2)


def write_report(device, report):
    written = device.write(report)
    if written != len(report):
        raise OSError(f"HID write returned {written}, expected {len(report)} bytes")


def expect_ack(device, session, kind, page=COMMAND_PAGE):
    # A fresh attempt can encounter a queued ACK from an interrupted session.
    # Discard it without extending the original deadline.
    deadline = time.monotonic() + ACK_TIMEOUT_MS / 1000
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        reply = bytes(device.read(ACK.size, max(1, int(remaining * 1000))))
        if not reply:
            break
        if len(reply) != ACK.size:
            raise OSError(f"Invalid ACK length {len(reply)}")
        report_id, event, index, version, token = ACK.unpack(reply)
        if report_id != ACK_ID or version != VERSION:
            raise OSError(f"Unexpected bootloader reply {reply.hex(' ')}")
        if token != session:
            continue
        if event != kind or index != page:
            raise OSError(f"Out-of-sequence ACK for event {event}, page {index}")
        return
    raise TimeoutError("Timed out waiting for the bootloader ACK")


def upload(device, image):
    validate_image(image)
    session = secrets.randbelow(0xFFFFFFFF) + 1
    header = image[HEADER_OFFSET:HEADER_OFFSET + HEADER.size]
    pages = (len(image) + PAGE_SIZE - 1) // PAGE_SIZE

    def command(opcode):
        write_report(device, COMMAND.pack(COMMAND_ID, opcode, VERSION, 0, session, header))
        expect_ack(device, session, opcode)

    stage = "start"
    try:
        command(START)
        for page in range(pages):
            stage = f"page {page + 1}/{pages}"
            base = page * PAGE_SIZE
            block = image[base:base + PAGE_SIZE]
            for chunk, offset in enumerate(range(0, len(block), CHUNK_SIZE)):
                payload = block[offset:offset + CHUNK_SIZE]
                report = DATA.pack(DATA_ID, page, chunk, len(payload), session,
                                   payload.ljust(CHUNK_SIZE, b"\xff"))
                write_report(device, report)
            expect_ack(device, session, PAGE_ACK, page)
            print(f"\rAcknowledged {stage}", end="", flush=True)

        stage = "finish"
        command(FINISH)
    except OSError as exc:
        raise OSError(f"Update failed at {stage}. {exc}") from exc
    finally:
        print()


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        epilog="Requires hidapi and, for automatic CLI entry, pyserial.",
    )
    parser.add_argument("firmware", type=Path, help="Stamped WM150 application linked at 0x08009000")
    entry = parser.add_mutually_exclusive_group()
    entry.add_argument("-p", "--port", help="WM150 CLI port, e.g. COM21 (default: detect 28E9:018A)")
    entry.add_argument("--hid-only", action="store_true", help="Skip the CLI and wait for manual HID entry")
    args = parser.parse_args()
    try:
        image = load_image(args.firmware)
        print(f"{args.firmware} ({len(image):,} bytes)")
        with closing(open_bootloader(args.port, args.hid_only)) as device:
            upload(device, image)
    except (OSError, RuntimeError, ValueError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("Cancelled. Run the updater again to start a new transfer.", file=sys.stderr)
        return 130
    print("Bootloader confirmed CRC32 and committed the application. The WM150 should restart.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
