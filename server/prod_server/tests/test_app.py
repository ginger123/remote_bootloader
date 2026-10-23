import io
import unittest

from lora_backend import ota_protocol as ota
from lora_backend.build_image import ESP_IMAGE_MAGIC
from lora_prod_server.app import create_app
from lora_prod_server.serving import ResponderRouter

FIRMWARE = bytes([ESP_IMAGE_MAGIC]) + b"\x01" * 99


class FakeLink:
    def status(self) -> dict:
        return {"port": "COM0", "connected": True, "error": None}


class AppTest(unittest.TestCase):
    def setUp(self) -> None:
        self.router = ResponderRouter()
        self.client = create_app(self.router, FakeLink()).test_client()

    def upload(self, device_id: int, data: bytes = FIRMWARE, ver: str | None = "5",
               name: str | None = "sensor fw"):
        form = {"file": (io.BytesIO(data), "fw.bin")}
        if ver is not None:
            form["ver"] = ver
        if name is not None:
            form["name"] = name
        return self.client.post(f"/api/devices/{device_id}/image", data=form)

    def test_status(self) -> None:
        self.router.handle(ota.VersionReq(3, 1))
        body = self.client.get("/api/status").get_json()
        self.assertTrue(body["backend"]["connected"])
        self.assertEqual(body["devices"]["3"]["seen"]["current_ver"], 1)

    def test_upload_is_visible_in_status(self) -> None:
        resp = self.upload(4)
        self.assertEqual(resp.status_code, 201)
        self.assertEqual(resp.get_json()["image"]["ver"], 5)
        image = self.client.get("/api/status").get_json()["devices"]["4"]["image"]
        self.assertEqual((image["name"], image["ver"], image["num_sectors"]), ("sensor fw", 5, 1))

    def test_bad_uploads_are_rejected(self) -> None:
        for resp in (self.upload(4, ver=None), self.upload(4, ver="x"), self.upload(4, ver="-1"),
                     self.upload(4, data=b"\x00" * 100), self.upload(0x10000),
                     self.upload(4, name=None), self.upload(4, name="  "), self.upload(4, name="x" * 65)):
            self.assertEqual(resp.status_code, 400)
            self.assertIn("error", resp.get_json())
        self.assertEqual(self.router.snapshot(), {})

    def test_delete_unassigns(self) -> None:
        self.upload(4)
        self.assertEqual(self.client.delete("/api/devices/4/image").status_code, 204)
        self.assertEqual(self.client.delete("/api/devices/4/image").status_code, 404)

    def test_page_and_form(self) -> None:
        self.router.handle(ota.VersionReq(3, 1))
        self.assertIn(b"<td>3</td>", self.client.get("/").data)
        resp = self.client.post("/upload", data={"device_id": "3", "ver": "2", "name": "sensor fw",
                                                 "file": (io.BytesIO(FIRMWARE), "fw.bin")})
        self.assertEqual(resp.status_code, 302)
        self.assertEqual(self.router.snapshot()[3]["image"]["ver"], 2)


if __name__ == "__main__":
    unittest.main()
