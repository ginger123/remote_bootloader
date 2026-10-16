import hashlib
import random
import unittest
import zlib

from lora_backend import ota_protocol as ota
from lora_backend.ota_responder import NUM_SECTORS, OtaResponder, pad_to_sectors, respond_loop
from lora_backend.protocol import LoraPacket

DEVICE_ID = 1
VER = 8
IMAGE = random.Random(0).randbytes(NUM_SECTORS * ota.SECTOR_SIZE)
NUM_BLOCKS = NUM_SECTORS * ota.BLOCKS_PER_SECTOR


class OtaResponderTest(unittest.TestCase):
    def setUp(self) -> None:
        self.responder = OtaResponder(IMAGE)

    def test_image_must_be_whole_sectors(self) -> None:
        for image in (b"", IMAGE[:-1]):
            with self.assertRaises(ValueError):
                OtaResponder(image)

    def test_version_req_always_finds_a_new_version(self) -> None:
        for current_ver in (0, 7, 0xFFFFFFFF):
            (resp,) = self.responder.handle(ota.VersionReq(DEVICE_ID, current_ver))
            self.assertEqual(
                resp,
                ota.VersionResp(DEVICE_ID, (current_ver + 1) & 0xFFFFFFFF, NUM_SECTORS,
                                hashlib.sha256(IMAGE).digest()),
            )
            ota.encode(resp)

    def test_fixed_version_is_offered_to_every_front_unit(self) -> None:
        responder = OtaResponder(IMAGE, ver=5)
        sha256 = hashlib.sha256(IMAGE).digest()
        for current_ver in (0, 4, 5, 6):
            self.assertEqual(responder.handle(ota.VersionReq(DEVICE_ID, current_ver)),
                             [ota.VersionResp(DEVICE_ID, 5, NUM_SECTORS, sha256)])

    def test_fixed_version_aborts_requests_for_another_version(self) -> None:
        responder = OtaResponder(IMAGE, ver=5)
        for ver in (4, 6):
            requests = (
                ota.DataSingleListReq(DEVICE_ID, ver, (0,)),
                ota.DataRangeListReq(DEVICE_ID, ver, ((0, 1),)),
                ota.SectorHashReq(DEVICE_ID, ver, 0, 1),
            )
            for request in requests:
                self.assertEqual(responder.handle(request), [ota.Abort(DEVICE_ID, ver)])
        (data,) = responder.handle(ota.DataSingleListReq(DEVICE_ID, 5, (0,)))
        self.assertIsInstance(data, ota.Data)
        (sector_hash,) = responder.handle(ota.SectorHashReq(DEVICE_ID, 5, 0, 1))
        self.assertIsInstance(sector_hash, ota.SectorHashResp)

    def test_pad_to_sectors(self) -> None:
        self.assertEqual(pad_to_sectors(IMAGE), IMAGE)
        self.assertEqual(pad_to_sectors(b""), b"")
        self.assertEqual(pad_to_sectors(IMAGE[:-3]), IMAGE[:-3] + b"\xff" * 3)
        self.assertEqual(pad_to_sectors(b"\x01"), b"\x01" + b"\xff" * (ota.SECTOR_SIZE - 1))

    def test_whole_image_range_returns_every_block_in_order(self) -> None:
        responses = self.responder.handle(ota.DataRangeListReq(DEVICE_ID, VER, ((0, NUM_BLOCKS),)))
        self.assertEqual([r.block_num for r in responses], list(range(NUM_BLOCKS)))
        self.assertTrue(all(isinstance(r, ota.Data) and VER == r.ver and DEVICE_ID == r.device_id for r in responses))
        self.assertEqual(b"".join(r.data for r in responses), IMAGE)

    def test_several_ranges(self) -> None:
        responses = self.responder.handle(ota.DataRangeListReq(DEVICE_ID, VER, ((5, 7), (NUM_BLOCKS - 2, NUM_BLOCKS), (3, 3))))
        self.assertEqual([r.block_num for r in responses], [5, 6, NUM_BLOCKS - 2, NUM_BLOCKS - 1])

    def test_single_list(self) -> None:
        responses = self.responder.handle(ota.DataSingleListReq(DEVICE_ID, VER, (NUM_BLOCKS - 1, 0)))
        self.assertEqual([r.block_num for r in responses], [NUM_BLOCKS - 1, 0])
        self.assertEqual(responses[0].data, IMAGE[-ota.BLOCK_SIZE:])
        self.assertEqual(responses[1].data, IMAGE[:ota.BLOCK_SIZE])

    def test_bad_data_request_is_aborted(self) -> None:
        requests = (
            ota.DataSingleListReq(DEVICE_ID, VER, (0, NUM_BLOCKS)),
            ota.DataRangeListReq(DEVICE_ID, VER, ((0, NUM_BLOCKS + 1),)),
            ota.DataRangeListReq(DEVICE_ID, VER, ((0, 0xFFFFFFFF),)),
            ota.DataRangeListReq(DEVICE_ID, VER, ((5, 4),)),
        )
        for request in requests:
            self.assertEqual(self.responder.handle(request), [ota.Abort(DEVICE_ID, VER)])

    def test_sector_hash(self) -> None:
        for start, end in ((0, NUM_SECTORS), (1, 2)):
            (resp,) = self.responder.handle(ota.SectorHashReq(DEVICE_ID, VER, start, end))
            crc32 = zlib.crc32(IMAGE[start * ota.SECTOR_SIZE:end * ota.SECTOR_SIZE])
            self.assertEqual(resp, ota.SectorHashResp(DEVICE_ID, VER, start, end, crc32))

    def test_bad_sector_range_is_ignored(self) -> None:
        for start, end in ((0, NUM_SECTORS + 1), (2, 2), (2, 1)):
            self.assertEqual(self.responder.handle(ota.SectorHashReq(DEVICE_ID, VER, start, end)), [])

    def test_update_complete_is_acked(self) -> None:
        (resp,) = self.responder.handle(ota.UpdateComplete(DEVICE_ID, VER, ota.Status.FAILED))
        self.assertEqual(resp, ota.UpdateCompleteAck(DEVICE_ID, VER, ota.Status.FAILED))

    def test_refused_downgrade_is_acked(self) -> None:
        (resp,) = self.responder.handle(ota.UpdateComplete(DEVICE_ID, VER, ota.Status.REFUSED_DOWNGRADE))
        self.assertEqual(resp, ota.UpdateCompleteAck(DEVICE_ID, VER, ota.Status.REFUSED_DOWNGRADE))

    def test_update_complete_is_recorded(self) -> None:
        self.assertIsNone(self.responder.completed)
        packet = ota.UpdateComplete(DEVICE_ID, VER, ota.Status.OK)
        self.responder.handle(packet)
        self.assertEqual(self.responder.completed, packet)

    def test_version_req_marks_offered(self) -> None:
        self.assertFalse(self.responder.offered)
        self.responder.handle(ota.VersionReq(DEVICE_ID, 0))
        self.assertTrue(self.responder.offered)

    def test_only_the_given_device_id_is_answered(self) -> None:
        responder = OtaResponder(IMAGE, device_id=DEVICE_ID)
        other = DEVICE_ID + 1
        for packet in (ota.VersionReq(other, 0), ota.DataSingleListReq(other, VER, (0,)),
                       ota.SectorHashReq(other, VER, 0, 1), ota.UpdateComplete(other, VER, ota.Status.OK)):
            self.assertEqual(responder.handle(packet), [])
        self.assertFalse(responder.offered)
        self.assertIsNone(responder.completed)
        (resp,) = responder.handle(ota.VersionReq(DEVICE_ID, 0))
        self.assertIsInstance(resp, ota.VersionResp)

    def test_without_device_id_every_front_unit_is_answered(self) -> None:
        for device_id in (0, DEVICE_ID, 0xFFFF):
            (resp,) = self.responder.handle(ota.VersionReq(device_id, 0))
            self.assertEqual(resp.device_id, device_id)

    def test_backend_packets_get_no_reply(self) -> None:
        for packet in (ota.UpdateCompleteAck(DEVICE_ID, VER, ota.Status.OK), ota.Abort(DEVICE_ID, VER)):
            self.assertEqual(self.responder.handle(packet), [])


class FakeDevice:
    """Hands out the given packets, then nothing; records what is sent."""

    def __init__(self, packets: list[ota.Packet]) -> None:
        self.rx = [LoraPacket(ota.encode(p), -50.0, 10.0) for p in packets]
        self.tx: list[ota.Packet] = []

    def recv_lora(self, timeout: float | None = None) -> LoraPacket | None:
        return self.rx.pop(0) if self.rx else None

    def send_lora(self, payload: bytes) -> None:
        self.tx.append(ota.decode(payload))


class RespondLoopTest(unittest.TestCase):
    def test_returns_once_update_complete_is_acked(self) -> None:
        complete = ota.UpdateComplete(DEVICE_ID, 1, ota.Status.OK)
        device = FakeDevice([ota.VersionReq(DEVICE_ID, 0), complete])
        self.assertEqual(respond_loop(device, OtaResponder(IMAGE), until_complete=True), complete)
        self.assertEqual(device.tx[-1], ota.UpdateCompleteAck(DEVICE_ID, 1, ota.Status.OK))

    def test_timeout_without_a_request(self) -> None:
        device = FakeDevice([ota.VersionReq(DEVICE_ID + 1, 0)])
        responder = OtaResponder(IMAGE, device_id=DEVICE_ID)
        self.assertIsNone(respond_loop(device, responder, until_complete=True, timeout=0))
        self.assertEqual(device.tx, [])


if __name__ == "__main__":
    unittest.main()
