"""Fill the WM150 ELF's reserved CRC field before extracting the application BIN."""

from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from fw_update import HEADER, HEADER_OFFSET, MAGIC, TARGET, image_crc, validate_image


def stamp(objcopy, elf):
    with TemporaryDirectory(dir=elf.parent) as directory:
        raw = Path(directory) / "application.bin"
        header = Path(directory) / "header.bin"
        subprocess.run([objcopy, "-O", "binary", elf, raw], check=True)
        image = bytearray(raw.read_bytes())
        end = HEADER_OFFSET + HEADER.size
        # The linker supplies the target and exact load length independently
        # of the bytes extracted here. Never stamp an arbitrary input BIN.
        if image[HEADER_OFFSET:end] != HEADER.pack(MAGIC, TARGET, len(image), 0):
            raise ValueError("Missing WM150 linker header or unexpected load length")
        crc = image_crc(image)
        image[HEADER_OFFSET:end] = HEADER.pack(MAGIC, TARGET, len(image), crc)
        validate_image(image)
        header.write_bytes(image[HEADER_OFFSET:end])
        subprocess.run([objcopy, "--update-section", f".wm_image={header}", elf], check=True)
        print(f"WM150 application   {len(image)} bytes   CRC32 {crc:08X}")


if __name__ == "__main__":
    try:
        stamp(sys.argv[1], Path(sys.argv[2]))
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"Image stamping failed. {exc}")
