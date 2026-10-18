"""OTA test backend: serves a random 7-sector image, or an image file, to ota_part.

Answers every VERSION_REQ with the version of the image (--ver, or without it one above the front
unit's), then serves the data requests, the sector hash requests and UPDATE_COMPLETE for it. With
--ver, requests for any other version are answered with ABORT.

Run from server/:  python -m lora_backend.ota_responder --port COM6
"""
from __future__ import annotations

import argparse
import hashlib
import logging
import os
import random
import time
import zlib
from pathlib import Path

from . import ota_protocol
from .device import DEFAULT_BAUDRATE, BackendDevice, DeviceError
from .ota_protocol import (
    BLOCK_SIZE,
    SECTOR_SIZE,
    Abort,
    Data,
    DataRangeListReq,
    DataSingleListReq,
    Packet,
    SectorHashReq,
    SectorHashResp,
    Status,
    UpdateComplete,
    UpdateCompleteAck,
    VersionReq,
    VersionResp,
)

log = logging.getLogger("ota_responder")

RX_WAIT_S = 5.0
NUM_SECTORS = 7
# A DATA burst is logged once per this many blocks instead of once per packet.
DATA_LOG_PERIOD = 16
# Erased flash: what the front unit's slot holds behind an image that ends inside a sector.
PAD_BYTE = b"\xff"


def pad_to_sectors(image: bytes) -> bytes:
    """image filled up to whole sectors; SHA256, CRCs and blocks refer to the padded image."""
    return image + PAD_BYTE * (-len(image) % SECTOR_SIZE)


class OtaResponder:
    """Decides the replies to the front unit's packets. No I/O here."""

    def __init__(self, image: bytes, ver: int | None = None, device_id: int | None = None) -> None:
        """ver is the version of the image. None makes it one ahead of whoever asks.

        device_id: answer only this front unit. None answers every front unit.
        """
        if 0 == len(image) or 0 != len(image) % SECTOR_SIZE:
            raise ValueError(f"image of {len(image)} bytes is not whole {SECTOR_SIZE}-byte sectors")
        self.image = image
        self.ver = ver
        self.device_id = device_id
        self.num_sectors = len(image) // SECTOR_SIZE
        self.num_blocks = len(image) // BLOCK_SIZE
        self.sha256 = hashlib.sha256(image).digest()
        # Set once a VERSION_RESP was sent, i.e. an update may be in progress.
        self.offered = False
        # The last UPDATE_COMPLETE that was acked.
        self.completed: UpdateComplete | None = None
        self._ignored_ids: set[int] = set()

    def handle(self, packet: Packet) -> list[Packet]:
        """Replies to one received packet, in the order they are to be sent."""
        if self.device_id is not None and packet.device_id != self.device_id:
            # Logged once per id: an ignored front unit keeps asking.
            if packet.device_id not in self._ignored_ids:
                self._ignored_ids.add(packet.device_id)
                log.info("ignoring front unit %d, only %d is answered", packet.device_id, self.device_id)
            return []
        # TODO: responde via a registry with handlers for each packet type
        if isinstance(packet, VersionReq):
            # Without a fixed version: always one ahead of the front unit, so every request finds
            # a new version. The front unit decides what to do with the offer.
            new_ver = (packet.current_ver + 1) & 0xFFFFFFFF if self.ver is None else self.ver
            self.offered = True
            return [VersionResp(packet.device_id, new_ver, self.num_sectors, self.sha256)]
        if isinstance(packet, (DataSingleListReq, DataRangeListReq, SectorHashReq)) and not self._has_version(packet.ver):
            log.warning("ver %d is not the %d of the image in %s", packet.ver, self.ver, packet)
            return [Abort(packet.device_id, packet.ver)]
        if isinstance(packet, DataSingleListReq):
            return self._data(packet, list(packet.block_nums))
        if isinstance(packet, DataRangeListReq):
            # Checked before the ranges are expanded: a bad one may span billions of blocks.
            if any(start > end or end > self.num_blocks for start, end in packet.ranges):
                log.warning("block range inverted or outside the %d of the image in %s", self.num_blocks, packet)
                return [Abort(packet.device_id, packet.ver)]
            return self._data(packet, [block_num for start, end in packet.ranges for block_num in range(start, end)])
        if isinstance(packet, SectorHashReq):
            return self._sector_hash(packet)
        # UpdateCompleteAck is a subclass of UpdateComplete, but it is never ours to answer.
        if isinstance(packet, UpdateComplete) and not isinstance(packet, UpdateCompleteAck):
            if Status.REFUSED_DOWNGRADE == packet.status:
                log.warning("front unit %d refused the downgrade to ver %d", packet.device_id, packet.ver)
            self.completed = packet
            return [UpdateCompleteAck(packet.device_id, packet.ver, packet.status)]
        return []

    def _has_version(self, ver: int) -> bool:
        # Without a fixed version the image is whatever version was last offered.
        return self.ver is None or ver == self.ver

    def _data(self, request: DataSingleListReq | DataRangeListReq, block_nums: list[int]) -> list[Packet]:
        if any(block_num >= self.num_blocks for block_num in block_nums):
            log.warning("block outside the %d of the image in %s", self.num_blocks, request)
            return [Abort(request.device_id, request.ver)]
        return [
            Data(request.device_id, request.ver, block_num,
                 self.image[block_num * BLOCK_SIZE:(block_num + 1) * BLOCK_SIZE])
            for block_num in block_nums
        ]

    def _sector_hash(self, request: SectorHashReq) -> list[Packet]:
        if not request.sector_start < request.sector_end <= self.num_sectors:
            log.warning("sector range outside the %d of the image in %s", self.num_sectors, request)
            return []
        crc32 = zlib.crc32(self.image[request.sector_start * SECTOR_SIZE:request.sector_end * SECTOR_SIZE])
        return [SectorHashResp(request.device_id, request.ver, request.sector_start, request.sector_end, crc32)]


def recv_packet(device: BackendDevice) -> Packet | None:
    """The next OTA packet from a front unit, or None after RX_WAIT_S or on a payload that isn't one."""
    lora_packet = device.recv_lora(timeout=RX_WAIT_S)
    if lora_packet is None:
        log.info("waiting for a request...")
        return None
    try:
        packet = ota_protocol.decode(lora_packet.payload)
    except ValueError as exc:
        log.warning("not an OTA packet (%s): %s", exc, lora_packet.payload.hex())
        return None
    log.info("RX %s rssi=%.1f dBm snr=%.1f dB", packet, lora_packet.rssi_dbm, lora_packet.snr_db)
    return packet


def send_replies(device: BackendDevice, replies: list[Packet]) -> bool:
    """Sends replies in order. False if one failed; the rest are dropped and the front unit re-asks."""
    for index, reply in enumerate(replies):
        try:
            device.send_lora(ota_protocol.encode(reply))
        except DeviceError as exc:
            log.error("TX %s failed: %s", reply, exc)
            return False
        if not isinstance(reply, Data):
            log.info("TX %s", reply)
        elif 0 == (index + 1) % DATA_LOG_PERIOD or index + 1 == len(replies):
            log.info("TX DATA %d/%d", index + 1, len(replies))
    return True


def respond_loop(device: BackendDevice, responder: OtaResponder, until_complete: bool = False,
                 timeout: float | None = None) -> UpdateComplete | None:
    """Answers the front unit's packets, forever by default.

    until_complete: return the UPDATE_COMPLETE (any status) once its ACK is sent.
    timeout: return None if no VERSION_REQ was answered within this many seconds. None waits forever.
    """
    deadline = None if timeout is None else time.monotonic() + timeout
    while True:
        # wait for timeout only while device hasn't responded - once it has there's no timeout
        if deadline is not None and (not responder.offered) and time.monotonic() >= deadline:
            return None
        packet = recv_packet(device)
        if packet is None:
            continue
        # Only once the ACK went out: otherwise the front unit repeats UPDATE_COMPLETE.
        if send_replies(device, responder.handle(packet)) and until_complete \
                and isinstance(packet, UpdateComplete) and responder.completed is packet:
            return packet


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", required=True, help="serial port of the backend board, e.g. COM6 or /dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUDRATE)
    parser.add_argument("--seed", type=int, help="generate the same image on every run")
    parser.add_argument("--ver", type=int, help="version of the image, offered to every front unit; without it "
                        "every VERSION_REQ is answered with a version one above the front unit's")
    parser.add_argument("--image", type=Path, help="serve this file (e.g. main_app's firmware.bin), padded to "
                        "whole sectors, instead of a random image")
    parser.add_argument("--device-id", type=int, help="answer only this front unit; without it every one")
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)-7s %(name)s: %(message)s")
    image_size = NUM_SECTORS * SECTOR_SIZE
    if args.image is not None:
        log.info("reading image")
        image = pad_to_sectors(args.image.read_bytes())
    elif args.seed is None:
        log.info("random with seed")
        image = os.urandom(image_size)
    else:
        log.info("random no seed")
        image = random.Random(args.seed).randbytes(image_size)
    responder = OtaResponder(image, args.ver, args.device_id)
    log.info("image: %d sectors, %d blocks, crc32=0x%08x sha256=%s...", responder.num_sectors,
             responder.num_blocks, zlib.crc32(image), responder.sha256[:4].hex())
    with BackendDevice(args.port, args.baud) as device:
        try:
            respond_loop(device, responder)
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
