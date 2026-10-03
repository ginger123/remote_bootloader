"""OTA packet test: answer each VERSION_REQ from ota_part with a fixed VERSION_RESP.

Run from server/:  python -m lora_backend.version_responder --port COM6
"""
from __future__ import annotations

import argparse
import hashlib
import logging

from . import ota_protocol
from .device import DEFAULT_BAUDRATE, BackendDevice, DeviceError
from .ota_protocol import Abort, VersionReq, VersionResp

log = logging.getLogger("version_responder")

RX_WAIT_S = 5.0
# Made-up update, only there to be recognized in the front unit's log.
TEST_NEW_VER = 7
TEST_NUM_SECTORS = 3
TEST_SHA256 = hashlib.sha256(b"version_responder").digest()


def respond_loop(device: BackendDevice, abort: bool) -> None:
    while True:
        lora_packet = device.recv_lora(timeout=RX_WAIT_S)
        if lora_packet is None:
            log.info("waiting for VERSION_REQ...")
            continue
        try:
            packet = ota_protocol.decode(lora_packet.payload)
        except ValueError as exc:
            log.warning("not an OTA packet (%s): %s", exc, lora_packet.payload.hex())
            continue
        log.info("RX %s rssi=%.1f dBm snr=%.1f dB", packet, lora_packet.rssi_dbm, lora_packet.snr_db)

        if not isinstance(packet, VersionReq):
            continue
        if abort:
            response = Abort(packet.device_id, packet.current_ver)
        else:
            response = VersionResp(packet.device_id, True, TEST_NEW_VER, TEST_NUM_SECTORS, TEST_SHA256)
        try:
            device.send_lora(ota_protocol.encode(response))
        except DeviceError as exc:
            log.error("TX %s failed: %s", response, exc)
            continue
        log.info("TX %s", response)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", required=True, help="serial port of the backend board, e.g. COM6 or /dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUDRATE)
    parser.add_argument("--abort", action="store_true", help="answer with ABORT instead of VERSION_RESP")
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)-7s %(name)s: %(message)s")
    with BackendDevice(args.port, args.baud) as device:
        try:
            respond_loop(device, args.abort)
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
