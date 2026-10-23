import hashlib
import unittest

from lora_backend import ota_protocol as ota
from lora_backend.build_image import ESP_IMAGE_MAGIC, to_ota_image
from lora_prod_server.serving import ResponderRouter


def firmware(fill: int, length: int = 100) -> bytes:
    return bytes([ESP_IMAGE_MAGIC]) + bytes([fill]) * (length - 1)


class ResponderRouterTest(unittest.TestCase):
    def setUp(self) -> None:
        self.router = ResponderRouter()

    def test_unassigned_device_gets_no_reply_but_is_recorded(self) -> None:
        self.assertEqual(self.router.handle(ota.VersionReq(7, 3)), [])
        device = self.router.snapshot()[7]
        self.assertIsNone(device["image"])
        self.assertEqual(device["seen"]["current_ver"], 3)
        self.assertEqual(device["seen"]["last_packet"], "VERSION_REQ")

    def test_each_device_gets_its_own_image(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "a.bin")
        self.router.assign(2, firmware(0x22, 5000), 9, "b.bin")
        for device_id, ver, fw in ((1, 5, firmware(0x11)), (2, 9, firmware(0x22, 5000))):
            image = to_ota_image(fw)
            (resp,) = self.router.handle(ota.VersionReq(device_id, 0))
            self.assertEqual(resp, ota.VersionResp(device_id, ver, len(image) // ota.SECTOR_SIZE,
                                                   hashlib.sha256(image).digest()))
            (data,) = self.router.handle(ota.DataSingleListReq(device_id, ver, (0,)))
            self.assertEqual(data.data, image[:ota.BLOCK_SIZE])

    def test_reassign_aborts_the_old_version(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "a.bin")
        self.router.assign(1, firmware(0x33), 6, "c.bin")
        self.assertEqual(self.router.handle(ota.DataSingleListReq(1, 5, (0,))), [ota.Abort(1, 5)])
        self.assertEqual(self.router.snapshot()[1]["image"]["name"], "c.bin")

    def test_bad_firmware_is_rejected(self) -> None:
        with self.assertRaises(ValueError):
            self.router.assign(1, b"\x00" * 100, 5, "bad.bin")
        self.assertEqual(self.router.snapshot(), {})

    def test_unassign(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "a.bin")
        self.assertTrue(self.router.unassign(1))
        self.assertFalse(self.router.unassign(1))
        self.assertEqual(self.router.handle(ota.VersionReq(1, 0)), [])

    def test_update_complete_status_is_recorded(self) -> None:
        self.router.assign(1, firmware(0x11), 5, "a.bin")
        (ack,) = self.router.handle(ota.UpdateComplete(1, 5, ota.Status.OK))
        self.assertEqual(ack, ota.UpdateCompleteAck(1, 5, ota.Status.OK))
        self.assertEqual(self.router.snapshot()[1]["seen"]["last_status"], ota.Status.OK)


if __name__ == "__main__":
    unittest.main()
