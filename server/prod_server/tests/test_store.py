import os
import sqlite3
import tempfile
import unittest

from lora_backend import ota_protocol as ota
from lora_backend.build_image import ESP_IMAGE_MAGIC
from lora_prod_server.serving import ResponderRouter
from lora_prod_server.store import FIRMWARE_NAME_MAX_LEN, Store, StoreError


def firmware(fill: int, length: int = 100) -> bytes:
    return bytes([ESP_IMAGE_MAGIC]) + bytes([fill]) * (length - 1)


class StoreTest(unittest.TestCase):
    def setUp(self) -> None:
        self.dir = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.dir.name, "test.db")
        self.stores: list[Store] = []
        self.router = self.open_router()

    def tearDown(self) -> None:
        for store in self.stores:
            store.close()
        self.dir.cleanup()

    def open_router(self) -> ResponderRouter:
        store = Store(self.path)
        self.stores.append(store)
        return ResponderRouter(store)

    def query(self, sql: str, *args) -> list[tuple]:
        conn = sqlite3.connect(self.path)
        try:
            return conn.execute(sql, args).fetchall()
        finally:
            conn.close()

    def test_assignment_survives_restart(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "sensor fw")
        (before,) = self.router.handle(ota.VersionReq(1, 0))
        restarted = self.open_router()
        self.assertEqual(restarted.handle(ota.VersionReq(1, 0)), [before])
        self.assertEqual(restarted.snapshot()[1]["image"]["name"], "sensor fw")

    def test_device_state_survives_restart(self) -> None:
        self.router.handle(ota.VersionReq(7, 3))
        seen = self.open_router().snapshot()[7]["seen"]
        self.assertEqual((seen["current_ver"], seen["last_packet"]), (3, "VERSION_REQ"))

    def test_same_bytes_under_two_names_are_two_firmwares(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "first")
        self.router.assign(2, firmware(0x11), 5, "second")
        self.assertEqual(self.query("SELECT name FROM firmwares ORDER BY firmware_id"), [("first",), ("second",)])

    def test_db_rejects_out_of_range_and_memory_stays_unchanged(self) -> None:
        for device_id, ver, name in ((0x10000, 5, "a"), (1, 0x100000000, "a"),
                                     (1, 5, "x" * (FIRMWARE_NAME_MAX_LEN + 1))):
            with self.assertRaises(sqlite3.IntegrityError):
                self.router.assign(device_id, firmware(0x11), ver, name)
        self.assertEqual(self.router.snapshot(), {})
        self.assertEqual(self.query("SELECT count(*) FROM firmwares"), [(0,)])

    def test_unassign_keeps_the_firmware_and_it_cant_be_deleted(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "a")
        self.assertTrue(self.router.unassign(1))
        self.assertEqual(self.query("SELECT count(*) FROM assignments"), [(0,)])
        self.assertEqual(self.query("SELECT kind, firmware_id FROM device_events ORDER BY event_id"),
                         [("ASSIGNED", 1), ("UNASSIGNED", 1)])
        conn = sqlite3.connect(self.path)
        conn.execute("PRAGMA foreign_keys = ON")
        with self.assertRaises(sqlite3.IntegrityError):
            conn.execute("DELETE FROM firmwares")
        conn.close()

    def test_only_state_changes_are_logged(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "a")
        self.router.handle(ota.VersionReq(1, 4))
        self.router.handle(ota.VersionReq(1, 4))
        for _ in range(3):
            self.router.handle(ota.DataSingleListReq(1, 5, (0,)))
        self.router.handle(ota.UpdateComplete(1, 5, ota.Status.OK))
        self.assertEqual(self.query("SELECT kind, ver, status FROM device_events ORDER BY event_id"),
                         [("ASSIGNED", 5, None), ("VERSION", 4, None), ("UPDATE_COMPLETE", 5, ota.Status.OK)])
        self.assertEqual(self.query("SELECT last_status, last_packet FROM devices"), [(ota.Status.OK, "UPDATE_COMPLETE")])

    def test_corrupted_firmware_is_not_served(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "a")
        self.router.assign(2, firmware(0x22), 5, "b")
        conn = sqlite3.connect(self.path)
        with conn:
            conn.execute("UPDATE firmwares SET data = ? WHERE name = 'a'", (firmware(0x99),))
        conn.close()
        with self.assertLogs("lora_prod_server.serving", "ERROR"):
            restarted = self.open_router()
        self.assertEqual(restarted.handle(ota.VersionReq(1, 0)), [])
        self.assertEqual(len(restarted.handle(ota.VersionReq(2, 0))), 1)

    def test_newer_schema_is_refused(self) -> None:
        conn = sqlite3.connect(self.path)
        conn.execute("PRAGMA user_version = 99")
        conn.close()
        with self.assertRaises(StoreError):
            Store(self.path)


if __name__ == "__main__":
    unittest.main()
