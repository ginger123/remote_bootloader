"""Which image each front unit is served: one OtaResponder per device_id. No I/O here."""
from __future__ import annotations

import threading
import time
from dataclasses import dataclass

from lora_backend.build_image import to_ota_image
from lora_backend.ota_protocol import Packet, UpdateComplete, UpdateCompleteAck, VersionReq
from lora_backend.ota_responder import OtaResponder


@dataclass
class Assignment:
    """The image assigned to one front unit."""

    name: str
    responder: OtaResponder
    assigned_at: float


@dataclass
class SeenDevice:
    """What the server last heard from one front unit."""

    last_seen: float
    last_packet: str
    current_device_ver: int | None = None
    last_status: int | None = None


class ResponderRouter:
    """Routes each front unit's packets to the OtaResponder of its own image.

    Thread-safe: handle() runs in the backend link's thread, the rest in Flask's.
    """

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._assignments: dict[int, Assignment] = {}
        self._seen: dict[int, SeenDevice] = {}

    def assign(self, device_id: int, firmware: bytes, ver: int, name: str) -> None:
        """Serve firmware (an app's firmware.bin) as version ver to device_id.

        Raises ValueError if firmware is not an app image that fits. Replacing an image during an
        update is safe: requests for the old version are answered with ABORT and the unit re-asks.
        """
        responder = OtaResponder(to_ota_image(firmware), ver, device_id)
        with self._lock:
            self._assignments[device_id] = Assignment(name, responder, time.time())

    def unassign(self, device_id: int) -> bool:
        """False if device_id had no image."""
        with self._lock:
            return self._assignments.pop(device_id, None) is not None

    def handle(self, packet: Packet) -> list[Packet]:
        with self._lock:
            self._record(packet)
            assignment = self._assignments.get(packet.device_id)
        # Units without an image get no reply: they keep running what they have.
        # Note that the entire protocol is built in a way that the backend might change
        # beneath the front-units feet.
        return [] if assignment is None else assignment.responder.handle(packet)

    def _record(self, packet: Packet) -> None:
        seen = self._seen.setdefault(packet.device_id, SeenDevice(0.0, ""))
        seen.last_seen = time.time()
        seen.last_packet = packet.TYPE.name
        if isinstance(packet, VersionReq):
            seen.current_device_ver = packet.current_ver
        elif isinstance(packet, UpdateComplete) and not isinstance(packet, UpdateCompleteAck):
            seen.last_status = packet.status

    def snapshot(self) -> dict[int, dict]:
        """Every seen or assigned device_id -> {"seen": ..., "image": ...}, either may be None."""
        with self._lock:
            device_ids = sorted(self._seen.keys() | self._assignments.keys())
            return {device_id: {"seen": self._seen_dict(device_id), "image": self._image_dict(device_id)}
                    for device_id in device_ids}

    def _seen_dict(self, device_id: int) -> dict | None:
        seen = self._seen.get(device_id)
        if seen is None:
            return None
        return {"last_seen": seen.last_seen, "last_packet": seen.last_packet,
                "current_ver": seen.current_device_ver, "last_status": seen.last_status}

    def _image_dict(self, device_id: int) -> dict | None:
        assignment = self._assignments.get(device_id)
        if assignment is None:
            return None
        responder = assignment.responder
        return {"name": assignment.name, "ver": responder.ver, "num_sectors": responder.num_sectors,
                "sha256": responder.sha256.hex(), "assigned_at": assignment.assigned_at}
