"""Example: build main_app and write the image file that ota_responder serves.

Of everything a build flashes (bootloader, partition table, otadata, app) only the app image,
firmware.bin, belongs in the main_app slot. It is copied here padded with 0xFF to whole sectors,
which is the image the front unit hashes.

Run from server/:  python -m lora_backend.build_image
Then:              python -m lora_backend.ota_responder --port COM6 --ver 1 --image images/main_app.bin
"""
from __future__ import annotations

import argparse
import hashlib
import shutil
import subprocess
import sys
from pathlib import Path

from .ota_protocol import BLOCK_SIZE, SECTOR_SIZE
from .ota_responder import pad_to_sectors

PROJECT_DIR = Path(__file__).resolve().parents[2]
PIO_ENV = "main_app"
FIRMWARE = PROJECT_DIR / ".pio" / "build" / PIO_ENV / "firmware.bin"
DEFAULT_OUT = PROJECT_DIR / "server" / "images" / "main_app.bin"
# First byte of every ESP-IDF app image (ESP_IMAGE_HEADER_MAGIC).
ESP_IMAGE_MAGIC = 0xE9


def find_pio() -> str:
    """pio from PATH, or from PlatformIO's own virtualenv, where the IDE installs it."""
    pio = shutil.which("pio")
    if pio is not None:
        return pio
    penv = Path.home() / ".platformio" / "penv"
    for candidate in (penv / "Scripts" / "pio.exe", penv / "bin" / "pio"):
        if candidate.is_file():
            return str(candidate)
    sys.exit("pio not found: neither on PATH nor in ~/.platformio/penv")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT, help=f"image file to write (default: {DEFAULT_OUT})")
    parser.add_argument("--no-build", action="store_true", help="use the firmware.bin of the last build")
    args = parser.parse_args()

    if not args.no_build:
        subprocess.run([find_pio(), "run", "-e", PIO_ENV, "-d", str(PROJECT_DIR)], check=True)
    if not FIRMWARE.is_file():
        sys.exit(f"{FIRMWARE} not found, build {PIO_ENV} first")

    firmware = FIRMWARE.read_bytes()
    if 0 == len(firmware) or ESP_IMAGE_MAGIC != firmware[0]:
        sys.exit(f"{FIRMWARE} is not an ESP-IDF app image")
    image = pad_to_sectors(firmware)

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(image)
    print(f"{args.out}: {len(firmware)} bytes padded to {len(image)} = {len(image) // SECTOR_SIZE} sectors, "
          f"{len(image) // BLOCK_SIZE} blocks, sha256={hashlib.sha256(image).hexdigest()}")
    print(f"serve it with: python -m lora_backend.ota_responder --port <PORT> --ver <N> --image {args.out}")


if __name__ == "__main__":
    main()
