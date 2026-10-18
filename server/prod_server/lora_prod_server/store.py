"""SQLite persistence: uploaded firmwares, assignments, latest device state and an event log.

Every mutation is a single transaction, so the file never holds half of an assign. See schema.sql.
"""
from __future__ import annotations

import sqlite3
import threading
from dataclasses import dataclass
from importlib import resources

SCHEMA_VERSION = 1
# Must match the CHECK on firmwares.name in schema.sql.
FIRMWARE_NAME_MAX_LEN = 64
BUSY_TIMEOUT_MS = 5000


class StoreError(Exception):
    """The DB file can't be used: corrupt, or written by a newer server."""


@dataclass
class StoredAssignment:
    device_id: int
    firmware_id: int
    name: str
    ver: int
    assigned_at: float
    sha256: bytes
    data: bytes


@dataclass
class StoredDevice:
    device_id: int
    first_seen: float
    last_seen: float
    last_packet: str
    current_ver: int | None
    last_status: int | None


@dataclass
class Event:
    """A device_events row to add. firmware_id is filled in from the current assignment."""

    kind: str  # VERSION, UPDATE_COMPLETE, ASSIGNED or UNASSIGNED
    ver: int | None = None
    status: int | None = None


class Store:
    """Thread-safe: one connection, serialized by a lock."""

    def __init__(self, path: str) -> None:
        self._lock = threading.Lock()
        self._conn = sqlite3.connect(path, check_same_thread=False)
        try:
            self._conn.execute("PRAGMA foreign_keys = ON")
            self._conn.execute(f"PRAGMA busy_timeout = {BUSY_TIMEOUT_MS}")
            self._conn.execute("PRAGMA journal_mode = WAL")
            # Writes are rare (uploads and a few packets per update) and the firmwares matter more than speed.
            self._conn.execute("PRAGMA synchronous = FULL")
            self._check_integrity()
            self._migrate()
        except Exception:
            self._conn.close()
            raise

    def close(self) -> None:
        with self._lock:
            self._conn.close()

    def _check_integrity(self) -> None:
        (result,) = self._conn.execute("PRAGMA quick_check").fetchone()
        if "ok" != result:
            raise StoreError(f"database is corrupt: {result}")

    def _migrate(self) -> None:
        (version,) = self._conn.execute("PRAGMA user_version").fetchone()
        if 0 == version:
            schema = resources.files(__package__).joinpath("schema.sql").read_text(encoding="utf-8")
            # user_version is part of the transaction: a crash leaves either nothing or the whole schema.
            self._conn.executescript(f"BEGIN;\n{schema}\nPRAGMA user_version = {SCHEMA_VERSION};\nCOMMIT;")
        elif SCHEMA_VERSION != version:
            raise StoreError(f"database schema version {version}, this server knows {SCHEMA_VERSION}")

    def load_assignments(self) -> list[StoredAssignment]:
        with self._lock:
            rows = self._conn.execute(
                "SELECT a.device_id, a.firmware_id, f.name, a.ver, a.assigned_at, f.sha256, f.data"
                " FROM assignments a JOIN firmwares f USING (firmware_id) ORDER BY a.device_id").fetchall()
        return [StoredAssignment(*row) for row in rows]

    def load_devices(self) -> list[StoredDevice]:
        with self._lock:
            rows = self._conn.execute(
                "SELECT device_id, first_seen, last_seen, last_packet, current_ver, last_status"
                " FROM devices ORDER BY device_id").fetchall()
        return [StoredDevice(*row) for row in rows]

    def assign(self, device_id: int, name: str, firmware: bytes, sha256: bytes, ver: int, at: float) -> int:
        """Stores the firmware and makes it device_id's assignment. Returns the new firmware_id."""
        with self._lock, self._conn:
            firmware_id = self._conn.execute(
                "INSERT INTO firmwares (name, sha256, size, data, uploaded_at) VALUES (?, ?, ?, ?, ?)",
                (name, sha256, len(firmware), firmware, at)).lastrowid
            self._conn.execute(
                "INSERT INTO assignments (device_id, firmware_id, ver, assigned_at) VALUES (?, ?, ?, ?)"
                " ON CONFLICT (device_id) DO UPDATE SET firmware_id = excluded.firmware_id, ver = excluded.ver,"
                " assigned_at = excluded.assigned_at",
                (device_id, firmware_id, ver, at))
            self._add_event(device_id, at, Event("ASSIGNED", ver))
        return firmware_id

    def unassign(self, device_id: int, at: float) -> bool:
        """False if device_id had no assignment. The firmware itself is kept: the history refers to it."""
        with self._lock, self._conn:
            # Logged first, while the assignment still names the firmware being removed.
            if self._conn.execute("SELECT 1 FROM assignments WHERE device_id = ?", (device_id,)).fetchone() is None:
                return False
            self._add_event(device_id, at, Event("UNASSIGNED"))
            self._conn.execute("DELETE FROM assignments WHERE device_id = ?", (device_id,))
        return True

    def record_device(self, device: StoredDevice, events: list[Event]) -> None:
        """Upserts the latest state of device (first_seen is kept on update) and appends events."""
        with self._lock, self._conn:
            self._conn.execute(
                "INSERT INTO devices (device_id, first_seen, last_seen, last_packet, current_ver, last_status)"
                " VALUES (?, ?, ?, ?, ?, ?)"
                " ON CONFLICT (device_id) DO UPDATE SET last_seen = excluded.last_seen,"
                " last_packet = excluded.last_packet, current_ver = excluded.current_ver,"
                " last_status = excluded.last_status",
                (device.device_id, device.first_seen, device.last_seen, device.last_packet, device.current_ver,
                 device.last_status))
            for event in events:
                self._add_event(device.device_id, device.last_seen, event)

    def _add_event(self, device_id: int, at: float, event: Event) -> None:
        """Caller holds the lock and the transaction."""
        self._conn.execute(
            "INSERT INTO device_events (device_id, at, kind, ver, status, firmware_id) VALUES (?, ?, ?, ?, ?,"
            " (SELECT firmware_id FROM assignments WHERE device_id = ?))",
            (device_id, at, event.kind, event.ver, event.status, device_id))
