import unittest

from lora_backend import ota_protocol as ota
from lora_backend.build_image import ESP_IMAGE_MAGIC, MAX_APP_IMAGE_SIZE, to_ota_image


class ToOtaImageTest(unittest.TestCase):
    def test_app_image_is_padded_to_sectors(self) -> None:
        firmware = bytes([ESP_IMAGE_MAGIC]) + b"\x01" * 100
        self.assertEqual(to_ota_image(firmware), firmware + b"\xff" * (ota.SECTOR_SIZE - len(firmware)))

    def test_not_an_app_image_is_rejected(self) -> None:
        for firmware in (b"", b"\x00" * ota.SECTOR_SIZE):
            with self.assertRaises(ValueError):
                to_ota_image(firmware)

    def test_size_limit(self) -> None:
        firmware = bytes([ESP_IMAGE_MAGIC]) + bytes(MAX_APP_IMAGE_SIZE - 1)
        self.assertEqual(len(to_ota_image(firmware)), MAX_APP_IMAGE_SIZE)
        with self.assertRaises(ValueError):
            to_ota_image(firmware + b"\x00")


if __name__ == "__main__":
    unittest.main()
