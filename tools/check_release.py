"""Offline WM150 release checks. Run after both firmware builds and native tests."""

from contextlib import redirect_stdout
from hashlib import sha256
import argparse
import io
from pathlib import Path
import re
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from bootloader.py_tool import fw_update as fw
from tools.binary_fw_file_merge import read_image

LOADER = ROOT / "bootloader/build/hid_bootloader"
STACK_RESERVE = 2048


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compact", action="store_true", help="Check the compact font build")
    adc = parser.add_mutually_exclusive_group()
    adc.add_argument("--dual", action="store_true", help="Check the explicit WM_FAST_DUAL_ADC=1 build")
    adc.add_argument("--sequential", action="store_true", help="Check the WM_FAST_DUAL_ADC=0 build")
    rate = parser.add_mutually_exclusive_group()
    rate.add_argument("--100khz", dest="fast_100khz", action="store_true",
                      help="Check the 100 kHz build")
    rate.add_argument("--200khz", dest="fast_200khz", action="store_true",
                      help="Check the experimental 200 kHz dual ADC build")
    args = parser.parse_args()
    if args.sequential and args.fast_200khz:
        parser.error("200 kHz requires dual ADC sampling")
    directory = ROOT / ("build/compact" if args.compact else "build")
    if args.sequential:
        directory /= "sequential"
    elif args.dual or args.fast_200khz:
        directory /= "dual"
    if args.fast_100khz or args.fast_200khz:
        directory /= "200khz" if args.fast_200khz else "100khz"
    target = directory / "wm150"
    print(f"Checking application {target.with_suffix('.bin')}", flush=True)
    require((fw.APP_BASE, fw.APP_END, fw.PAGE_SIZE) == (0x08009000, 0x0801F800, 1024),
            "Updater disagrees with the 90-page slot ending before settings")
    require((fw.RAM_BASE, fw.RAM_END) == (0x20000000, 0x20005000), "Unexpected SRAM range")
    check_image(LOADER, 0x08000000, 0x08003400)
    image = check_image(target, fw.APP_BASE, fw.APP_END)
    check_image(target.with_name("wm150-factory"), fw.APP_BASE, fw.APP_END, factory=True)
    replay(image)

    # Fill the last page with real data, including its final halfword.
    # Stamp only this in-memory test fixture. Leave the production files intact.
    full = bytearray(image.ljust(fw.APP_END - fw.APP_BASE, b"\xa5"))
    struct.pack_into("<II", full, 0x10C, len(full), 0)
    struct.pack_into("<I", full, 0x110, zlib.crc32(full))
    replay(bytes(full))


def check_image(path, base, limit, *, factory=False):
    """Cross-check the GNU map and ELF symbols against the installable bytes."""
    elf = path.with_suffix(".elf")
    binary = path.with_suffix(".bin")
    app = base == fw.APP_BASE
    image = fw.load_image(binary) if app and not factory else binary.read_bytes()
    require(0 < len(image) <= limit - base, f"{binary} outside flash budget")
    require(read_image(path.with_suffix(".hex"), base, limit) == image, f"{path} HEX differs from BIN")
    with TemporaryDirectory(dir=path.parent) as tmp:
        extracted = Path(tmp) / "from-elf.bin"
        subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", elf, extracted], check=True)
        require(image == extracted.read_bytes(), f"{binary} differs from {elf}")

    nm = subprocess.check_output(["arm-none-eabi-nm", "--defined-only", elf], text=True)
    # GCC LTO can emit nameless N (debug) records. Keep every named symbol.
    symbols = {name: int(addr, 16) for addr, _, name in
               (line.split(maxsplit=2) for line in nm.splitlines()
                if not re.fullmatch(r"[0-9a-fA-F]+ N *", line))}
    link_map = path.with_suffix(".map").read_text(encoding="utf-8", errors="replace")
    regions = {name: (int(addr, 16), int(size, 16)) for name, addr, size in
               re.findall(r"^(\S+)\s+(0x\w+)\s+(0x\w+)", link_map, re.MULTILINE)}
    require(regions["FLASH"] == (base, limit - base), f"{path} FLASH origin or length")
    require(regions["RAM"] == (fw.RAM_BASE, fw.RAM_END - fw.RAM_BASE), f"{path} RAM range")
    require(regions[".isr_vector"] == (base, 65 * 4), f"{path} vector table")
    require(symbols["__vector_table" if app else "boot_vectors"] == base, f"{path} VTOR")
    require(symbols["__stack_top" if app else "_estack"] == fw.RAM_END, f"{path} stack")
    data, data_size = regions[".data"]
    bss, bss_size = regions[".bss"]
    require(regions[".boot_request"] == (fw.RAM_BASE, 8) and symbols["wm_boot_request"] == fw.RAM_BASE,
            f"{path} HID request must occupy the first two SRAM words")
    require(data == fw.RAM_BASE + 8 and data + data_size <= bss, f"{path} RAM sections")
    require(symbols["__data_start" if app else "_sdata"] == data and
            symbols["__bss_start" if app else "_sbss"] == bss,
            f"{path} startup must leave the HID request untouched")
    require(symbols["__data_load" if app else "_sidata"] + data_size == base + len(image),
            f"{path} initial data missing from image")
    require(symbols["__bss_end" if app else "_ebss"] == bss + bss_size, f"{path} BSS end")
    margin = fw.RAM_END - STACK_RESERVE - (bss + bss_size)
    require(margin >= 0, f"{path} static RAM overlaps stack")
    check_vectors(image, symbols, regions[".text"], app)

    budget = 58212 if factory else limit - base
    print(f"{binary.name} at 0x{base:08X}, {len(image)} bytes, {budget-len(image)} free")
    print(f"  RAM 8 boot request + {data_size} data + {bss_size} BSS + {bss-data-data_size} alignment, "
          f"{margin} free after {STACK_RESERVE} stack reserve")
    print(f"  SHA256 {sha256(image).hexdigest()}")
    if app:
        require(symbols["__stack_limit"] == fw.RAM_END - STACK_RESERVE, "Unexpected stack limit")
        # Both builds accept the command. The updater checks the help text
        # before sending it, even when the installed loader may ignore it.
        require(b"bootloader\0" in image and b"USB HID loader" in image,
                "Missing bootloader command or updater help signature")
        if factory:
            require(len(image) <= budget and (path.parent / "app.upg").read_bytes() == image,
                    "Factory app.upg differs from BIN or exceeds the observed footprint")
            require(struct.unpack_from("<I", image, 4)[0] == 0x08009105 and
                    regions[".text"][0] == base + 0x104, "Unexpected factory reset entry")
            require(b"WMF1W150" not in image, "Factory image contains HID header")
        else:
            require(regions[".wm_image"] == (base + 0x104, 16) and image[0x104:0x10C] == b"WMF1W150",
                    "Unexpected HID header")
            require(image[0x114:0x118] == b"PA8?", "Missing application PA8 release check marker")
        require(symbols["__image_length"] == len(image), "Unexpected application length")
        dormant = {"start_notification_tones", "schedule_alert_tone", "notification_timer_event",
                   "load_meter_calibration", "service_factory_setup", "wm_periodic_tick",
                   "set_voltage_alert", "_printf_float"}
        require(dormant.isdisjoint(symbols), f"Unexpected linked code: {dormant.intersection(symbols)}")
        required = {"runtime_boot", "runtime_poll", "runtime_scan_isr", "ppm_sample", "ppm_fault",
                    "wm_store_save", "wm_model_scan", "lcd_draw_splash", "screen_meter",
                    "screen_fast", "cli_process", "usb_cdc_read", "usb_cdc_write",
                    "stream_poll", "wm_csv_adc", "wm_csv_measurement", "runtime_log_close",
                    "stream_fast_poll", "wm_fast_read", "wm_fast_push"}
        require(required.issubset(symbols), f"Missing application paths: {required.difference(symbols)}")
        start = symbols["firmware_version"] - base
        version = image[start:image.index(0, start)].decode("ascii")
        if factory:
            print(f"  {version}, raw app.upg layout verified")
        else:
            print(f"  {version}, CRC32 {struct.unpack_from('<I', image, 0x110)[0]:08X}")
    return image


def check_vectors(image, symbols, text, app):
    """Check all 65 words, including reserved holes and inactive TIMER2."""
    vectors = struct.unpack_from("<65I", image)
    require(vectors[0] == fw.RAM_END, "Unexpected initial MSP")
    active = {1: "Reset_Handler", 15: "SysTick_Handler", 36: "USBD_LP_CAN0_RX0_IRQHandler"}
    if app:
        active.update({27: "DMA0_Channel0_IRQHandler", 31: "DMA0_Channel4_IRQHandler"})
    reserved = {7, 8, 9, 10, 13, 59, 60, 61, 62, 63}
    start, length = text
    for index in range(1, len(vectors)):
        handler = active.get(index, "Default_Handler")
        if index in active:
            require(symbols[handler] != symbols["Default_Handler"], f"Weak {handler}")
        expected = 0 if index in reserved else symbols[handler] | 1
        require(vectors[index] == expected, f"Invalid vector {index} (0x{vectors[index]:08X})")
        require(not expected or start <= expected < start + length, f"{handler} outside .text")
    print(f"PASS  65 vectors, MSP 0x{vectors[0]:08X}, reset 0x{vectors[1]:08X}")


def replay(image):
    """Run the real updater against a fake HID device, then verify every reply in C."""
    trace = HidTrace()
    with redirect_stdout(io.StringIO()):
        fw.upload(trace, image)
    exe = LOADER.parent / "bootloader_test.exe"
    result = subprocess.check_output([exe, "--replay"], timeout=30,
                                     input=struct.pack("<I", len(image)) + image + trace.data)
    require(b"Replayed HID v4" in result, "Rebuild the native loader tests")
    print(result.decode("ascii").strip())


class HidTrace:
    def __init__(self):
        self.data = bytearray()

    def write(self, report):
        require(len(report) == 64, "Invalid SET_REPORT length")
        self.data.extend(report)
        return len(report)

    def read(self, size, timeout):
        require(size == 8 and timeout > 0, "Invalid ACK request")
        report = self.data[-64:]
        event, page = (report[1], 255) if report[0] == 1 else (3, report[1])
        ack = bytes([3, event, page, 4]) + report[4:8]
        self.data.extend(ack)
        return ack


def require(condition, message):
    if not condition:
        raise ValueError(message)


if __name__ == "__main__":
    try:
        main()
    except (KeyError, OSError, ValueError, struct.error, subprocess.SubprocessError) as exc:
        sys.exit(f"Release check failed. {exc}")
