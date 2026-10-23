"""Which image each front unit is served: one OtaResponder per device_id, persisted in an optional Store."""
from __future__ import annotations

import hashlib
import logging
import sqlite3
import threading
import time
from dataclasses import dataclass

from lora_backend.build_image import to_ota_image
from lora_backend.ota_protocol import Packet, UpdateComplete, UpdateCompleteAck, VersionReq
from lora_backend.ota_responder import OtaResponder

from .store import Event, Store, StoredDevice

log = logging.getLogger(__name__)

# A device in an update sends many packets; only the ones that change its state are always written.
LAST_SEEN_WRITE_INTERVAL = 30.0


@dataclass
class Assignment:
    """The image assigned to one front unit."""

    name: str
    responder: OtaResponder
    assigned_at: float


@dataclass
class SeenDevice:
    """What the server last heard from one front unit."""

    first_seen: float
    last_seen: float
    last_packet: str
    current_device_ver: int | None = None
    last_status: int | None = None


class ResponderRouter:
    """Routes each front unit's packets to the OtaResponder of its own image.

    Thread-safe: handle() runs in the backend link's thread, the rest in Flask's.
    With a store, the DB is written first and memory only after the commit, so the two never disagree.
    """

    def __init__(self, store: Store | None = None) -> None:
        self._lock = threading.Lock()
        self._store = store
        self._assignments: dict[int, Assignment] = {}
        self._seen: dict[int, SeenDevice] = {}
        self._last_write: dict[int, float] = {}
        if store is not None:
            self._restore(store)

    def _restore(self, store: Store) -> None:
        for row in store.load_assignments():
            if hashlib.sha256(row.data).digest() != row.sha256:
                log.error("device %d: firmware %d (%s) fails its sha256, not serving it",
                          row.device_id, row.firmware_id, row.name)
                continue
            try:
                responder = OtaResponder(to_ota_image(row.data), row.ver, row.device_id)
            except ValueError as exc:
                log.error("device %d: firmware %d (%s) is no longer a valid image: %s",
                          row.device_id, row.firmware_id, row.name, exc)
                continue
            self._assignments[row.device_id] = Assignment(row.name, responder, row.assigned_at)
        for row in store.load_devices():
            self._seen[row.device_id] = SeenDevice(row.first_seen, row.last_seen, row.last_packet,
                                                   row.current_ver, row.last_status)
            self._last_write[row.device_id] = row.last_seen

    def assign(self, device_id: int, firmware: bytes, ver: int, name: str) -> None:
        """Serve firmware (an app's firmware.bin) as version ver to device_id; name is the user's label for it.

        Raises ValueError if firmware is not an app image that fits, sqlite3.Error if it can't be stored.
        Replacing an image during an update is safe: requests for the old version are answered with ABORT
        and the unit re-asks.
        """
        responder = OtaResponder(to_ota_image(firmware), ver, device_id)
        now = time.time()
        with self._lock:
            if self._store is not None:
                self._store.assign(device_id, name, firmware, hashlib.sha256(firmware).digest(), ver, now)
            self._assignments[device_id] = Assignment(name, responder, now)

    def unassign(self, device_id: int) -> bool:
        """False if device_id had no image."""
        with self._lock:
            if device_id not in self._assignments:
                return False
            if self._store is not None:
                self._store.unassign(device_id, time.time())
            del self._assignments[device_id]
            return True

    def handle(self, packet: Packet) -> list[Packet]:
        with self._lock:
            self._record(packet)
            assignment = self._assignments.get(packet.device_id)
        # Units without an image get no reply: they keep running what they have.
        # Note that the entire protocol is built in a way that the backend might change
        # beneath the front-units feet.
        return [] if assignment is None else assignment.responder.handle(packet)

    def _record(self, packet: Packet) -> None:
        now = time.time()
        seen = self._seen.setdefault(packet.device_id, SeenDevice(now, now, ""))
        seen.last_seen = now
        seen.last_packet = packet.TYPE.name
        events = []
        # Note that currently no more than 1 even will be logged but that might change
        state_changing = False
        if isinstance(packet, VersionReq):
            state_changing = True
            if seen.current_device_ver != packet.current_ver:
                events.append(Event("VERSION", packet.current_ver))
            seen.current_device_ver = packet.current_ver
        elif isinstance(packet, UpdateComplete) and not isinstance(packet, UpdateCompleteAck):
            state_changing = True
            events.append(Event("UPDATE_COMPLETE", packet.ver, packet.status))
            seen.last_status = packet.status
        if self._store is None:
            return
        if not state_changing and now - self._last_write.get(packet.device_id, 0.0) < LAST_SEEN_WRITE_INTERVAL:
            return
        device = StoredDevice(packet.device_id, seen.first_seen, seen.last_seen, seen.last_packet,
                              seen.current_device_ver, seen.last_status)
        try:
            self._store.record_device(device, events)
        except sqlite3.Error:
            # The OTA protocol must keep running; memory still has the state for the page.
            log.exception("device %d: could not store %s", packet.device_id, packet.TYPE.name)
            return
        self._last_write[packet.device_id] = now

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
