import unittest

from lora_backend import ota_protocol as ota
from lora_backend.ota_protocol import decode, encode

DEV = 0x1234
HDR = "01 {:02x} 3412 "  # version, type, device_id
SHA = bytes(range(ota.SHA256_LEN))
BLOCK = bytes(range(ota.BLOCK_SIZE))

# (packet, bytes on the wire). The bytes are written by hand from the structs in
# lib/ota_proto/include/ota_proto.h, so they pin the Python layout to the C one.
GOLDEN = [
    (ota.VersionReq(DEV, current_ver=7), HDR.format(0x01) + "07000000"),
    (ota.VersionResp(DEV, True, new_ver=8, num_sectors=1024, sha256=SHA),
     HDR.format(0x02) + "01 08000000 0004" + SHA.hex()),
    (ota.VersionResp(DEV, False), HDR.format(0x02) + "00 00000000 0000" + "00" * ota.SHA256_LEN),
    (ota.DataSingleListReq(DEV, ver=8, block_nums=(0, 65535)), HDR.format(0x03) + "08000000 00000000 ffff0000"),
    (ota.DataRangeListReq(DEV, ver=8, ranges=((0, 64), (128, 65536))),
     HDR.format(0x04) + "08000000 00000000 40000000 80000000 00000100"),
    (ota.Data(DEV, ver=8, block_num=65535, data=BLOCK), HDR.format(0x05) + "08000000 ffff0000" + BLOCK.hex()),
    (ota.SectorHashReq(DEV, ver=8, sector_start=0, sector_end=1024), HDR.format(0x06) + "08000000 0000 0004"),
    (ota.SectorHashResp(DEV, ver=8, sector_start=0, sector_end=1024, crc32=0xDEADBEEF),
     HDR.format(0x07) + "08000000 0000 0004 efbeadde"),
    (ota.UpdateComplete(DEV, ver=8, status=ota.Status.OK), HDR.format(0x08) + "08000000 00"),
    (ota.UpdateCompleteAck(DEV, ver=8, status=ota.Status.FAILED), HDR.format(0x09) + "08000000 01"),
    (ota.Abort(DEV, ver=8), HDR.format(0x0A) + "08000000"),
]


class GoldenTest(unittest.TestCase):
    def test_encode(self):
        for packet, wire in GOLDEN:
            with self.subTest(packet=type(packet).__name__):
                self.assertEqual(encode(packet), bytes.fromhex(wire))

    def test_decode(self):
        for packet, wire in GOLDEN:
            with self.subTest(packet=type(packet).__name__):
                decoded = decode(bytes.fromhex(wire))
                self.assertIs(type(decoded), type(packet))
                self.assertEqual(decoded, packet)

    def test_every_type_is_covered(self):
        self.assertEqual({packet.TYPE for packet, _ in GOLDEN}, set(ota.PacketType))

    def test_fixed_sizes(self):
        # The static_assert values in ota_proto.h.
        sizes = {type(packet).__name__: len(bytes.fromhex(wire)) for packet, wire in GOLDEN}
        self.assertEqual(sizes, {
            "VersionReq": 8, "VersionResp": 43, "DataSingleListReq": 8 + 2 * 4, "DataRangeListReq": 8 + 2 * 8,
            "Data": 76, "SectorHashReq": 12, "SectorHashResp": 16, "UpdateComplete": 9, "UpdateCompleteAck": 9,
            "Abort": 8,
        })


class LimitsTest(unittest.TestCase):
    def test_geometry(self):
        self.assertEqual(ota.BLOCKS_PER_SECTOR, 64)
        self.assertEqual(ota.MAX_SECTORS, 1024)
        self.assertEqual(ota.MAX_BLOCKS, 65536)

    def test_full_lists_fit_one_lora_packet(self):
        self.assertEqual(ota.SINGLE_LIST_MAX_ENTRIES, 61)
        self.assertEqual(ota.RANGE_LIST_MAX_ENTRIES, 30)
        single = ota.DataSingleListReq(DEV, 1, tuple(range(ota.SINGLE_LIST_MAX_ENTRIES)))
        ranges = ota.DataRangeListReq(DEV, 1, tuple((n, n + 1) for n in range(ota.RANGE_LIST_MAX_ENTRIES)))
        for packet in (single, ranges):
            wire = encode(packet)
            self.assertLessEqual(len(wire), ota.MAX_PACKET_SIZE)
            self.assertEqual(decode(wire), packet)

    def test_too_many_entries(self):
        with self.assertRaises(ValueError):
            encode(ota.DataSingleListReq(DEV, 1, tuple(range(ota.SINGLE_LIST_MAX_ENTRIES + 1))))
        with self.assertRaises(ValueError):
            encode(ota.DataRangeListReq(DEV, 1, ((0, 1),) * (ota.RANGE_LIST_MAX_ENTRIES + 1)))

    def test_wrong_field_length(self):
        with self.assertRaises(ValueError):
            encode(ota.Data(DEV, 1, 0, bytes(ota.BLOCK_SIZE - 1)))
        with self.assertRaises(ValueError):
            encode(ota.VersionResp(DEV, True, 1, 1, bytes(ota.SHA256_LEN + 1)))


class MalformedTest(unittest.TestCase):
    def test_shorter_than_header(self):
        with self.assertRaises(ValueError):
            decode(b"\x01\x01\x34")

    def test_wrong_version(self):
        wire = bytearray(encode(ota.VersionReq(DEV, 7)))
        wire[0] = ota.PROTO_VERSION + 1
        with self.assertRaises(ValueError):
            decode(bytes(wire))

    def test_unknown_type(self):
        with self.assertRaises(ValueError):
            decode(bytes.fromhex("01 7f 3412"))

    def test_truncated_and_oversized(self):
        for packet, wire in GOLDEN:
            if isinstance(packet, (ota.DataSingleListReq, ota.DataRangeListReq)):
                continue
            wire = bytes.fromhex(wire)
            with self.subTest(packet=type(packet).__name__):
                with self.assertRaises(ValueError):
                    decode(wire[:-1])
                with self.assertRaises(ValueError):
                    decode(wire + b"\x00")

    def test_list_with_partial_entry(self):
        for packet in (ota.DataSingleListReq(DEV, 1, (5,)), ota.DataRangeListReq(DEV, 1, ((5, 6),))):
            with self.subTest(packet=type(packet).__name__):
                with self.assertRaises(ValueError):
                    decode(encode(packet)[:-1])
                with self.assertRaises(ValueError):
                    decode(encode(packet)[:6])  # version cut short


if __name__ == "__main__":
    unittest.main()
