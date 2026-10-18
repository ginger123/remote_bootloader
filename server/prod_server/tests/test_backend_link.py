import unittest

from lora_backend import ota_protocol as ota
from lora_backend.build_image import ESP_IMAGE_MAGIC
from lora_backend.device import LoraPacket
from lora_prod_server.backend_link import BackendLink
from lora_prod_server.serving import ResponderRouter


class RxExhausted(Exception):
    pass


class FakeDevice:
    """Hands out the given packets, then raises RxExhausted to end the endless loop."""

    def __init__(self, packets: list[ota.Packet]) -> None:
        self.rx = [LoraPacket(ota.encode(p), -50.0, 10.0) for p in packets]
        self.tx: list[ota.Packet] = []

    def recv_lora(self, timeout: float | None = None) -> LoraPacket | None:
        if not self.rx:
            raise RxExhausted
        return self.rx.pop(0)

    def send_lora(self, payload: bytes) -> None:
        self.tx.append(ota.decode(payload))


class ServeTest(unittest.TestCase):
    def test_only_assigned_units_are_answered(self) -> None:
        router = ResponderRouter()
        router.assign(1, bytes([ESP_IMAGE_MAGIC]) + bytes(99), 5, "a.bin")
        device = FakeDevice([ota.VersionReq(2, 0), ota.VersionReq(1, 0)])
        with self.assertRaises(RxExhausted):
            BackendLink("COM0", router)._serve(device)
        (resp,) = device.tx
        self.assertIsInstance(resp, ota.VersionResp)
        self.assertEqual((resp.device_id, resp.new_ver), (1, 5))


if __name__ == "__main__":
    unittest.main()
