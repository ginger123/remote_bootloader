"""Upload an app to a front unit over LoRa, through the backend board: PlatformIO's upload command.

Serves one firmware.bin to the first front unit that asks (or only to --device-id) and exits once
the front unit reports UPDATE_COMPLETE: 0 if it took the image, non-zero otherwise. For development,
one front unit at a time. See server/DEV_UPLOAD.md.
"""
from __future__ import annotations

import argparse
import logging
import sys
import zlib
from pathlib import Path

import serial

from .build_image import to_ota_image
from .device import DEFAULT_BAUDRATE, BackendDevice, DeviceError
from .ota_protocol import Status
from .ota_responder import OtaResponder, respond_loop

log = logging.getLogger("dev_upload")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("image", type=Path, help="the app's firmware.bin ($SOURCE in upload_command)")
    parser.add_argument("--port", required=True, help="serial port of the backend board, e.g. COM6 or /dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUDRATE)
    parser.add_argument("--device-id", type=int, help="update only this front unit; without it the first that asks")
    parser.add_argument("--ver", type=int, help="version of the image; without it one above the front unit's, "
                        "so every upload is taken")
    parser.add_argument("--timeout", type=float, help="give up if no front unit asks within this many seconds; "
                        "without it wait until Ctrl+C")
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)-7s %(name)s: %(message)s")
    try:
        image = to_ota_image(args.image.read_bytes())
    except (OSError, ValueError) as exc:
        sys.exit(f"{args.image}: {exc}")
    responder = OtaResponder(image, args.ver, args.device_id)
    log.info("%s: %d sectors, crc32=0x%08x", args.image, responder.num_sectors, zlib.crc32(image))
    target = "front unit %d" % args.device_id if args.device_id is not None else "any front unit"
    log.info("waiting for %s; it asks when its bootloader starts ota_part (reset it to ask now)", target)

    try:
        with BackendDevice(args.port, args.baud) as device:
            complete = respond_loop(device, responder, until_complete=True, timeout=args.timeout)
    except (serial.SerialException, DeviceError) as exc:
        sys.exit(f"backend board on {args.port}: {exc}")
    except KeyboardInterrupt:
        sys.exit("upload interrupted")

    if complete is None:
        sys.exit(f"no request from {target} within {args.timeout:g} s")
    if Status.OK != complete.status:
        try:
            status = Status(complete.status).name
        except ValueError:  # unknown status. defer to string cast
            status = str(complete.status)
        sys.exit(f"front unit {complete.device_id} did not take ver {complete.ver}: {status}")
    # if status was complete don't call sys.exit() - exit with 0 gracefully
    log.info("front unit %d updated to ver %d", complete.device_id, complete.ver)


if __name__ == "__main__":
    main()
