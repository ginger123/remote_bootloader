import struct
import unittest

from lora_backend import protocol
from lora_backend.protocol import Frame, FrameDecoder, RawText, TlvType, encode_frame


class EncodeTest(unittest.TestCase):
    def test_known_bytes(self):
        # type 0x01, len 2, "hi", zlib.crc32(b"\x01\x02\x00hi")
        self.assertEqual(encode_frame(TlvType.LORA_TX, b"hi"), bytes.fromhex("a55a 01 0200 6869 752e01c8"))

    def test_too_long(self):
        with self.assertRaises(ValueError):
            encode_frame(TlvType.LOG, bytes(protocol.MAX_VALUE_LEN + 1))


class DecodeTest(unittest.TestCase):
    def test_round_trip(self):
        frames = [Frame(TlvType.LORA_TX, b"PING 1"), Frame(TlvType.READY, b"\x01"), Frame(0x7F, b"")]
        stream = b"".join(encode_frame(f.type, f.value) for f in frames)
        self.assertEqual(FrameDecoder().feed(stream), frames)

    def test_split_reads(self):
        stream = encode_frame(TlvType.LOG, b"I (1) backend: hello\n") + encode_frame(TlvType.LORA_RX, b"\x00" * 9)
        decoder = FrameDecoder()
        items = []
        for byte in stream:
            items += decoder.feed(bytes([byte]))
        self.assertEqual([i.type for i in items], [TlvType.LOG, TlvType.LORA_RX])

    def test_raw_text_around_frames(self):
        frame = encode_frame(TlvType.READY, b"\x01")
        items = FrameDecoder().feed(b"rst:0x1 (POWERON_RESET)\r\n" + frame + b"tail")
        self.assertEqual(items, [RawText(b"rst:0x1 (POWERON_RESET)\r\n"), Frame(TlvType.READY, b"\x01"), RawText(b"tail")])

    def test_bad_crc_resyncs(self):
        good = encode_frame(TlvType.LORA_TX, b"ok")
        bad = bytearray(encode_frame(TlvType.LORA_TX, b"bad"))
        bad[-1] ^= 0xFF
        items = FrameDecoder().feed(bytes(bad) + good)
        self.assertEqual(items, [RawText(bytes(bad)), Frame(TlvType.LORA_TX, b"ok")])

    def test_truncated_frame_then_good_frame(self):
        # Device reset mid-frame: the frame that follows must still come out.
        good = encode_frame(TlvType.READY, b"\x01")
        truncated = encode_frame(TlvType.LOG, b"x" * 4)[:-3]
        items = FrameDecoder().feed(truncated + good)
        self.assertEqual(items[-1], Frame(TlvType.READY, b"\x01"))

    def test_oversized_length_is_not_a_frame(self):
        junk = protocol.SOF + struct.pack("<BH", TlvType.LOG, protocol.MAX_VALUE_LEN + 1)
        good = encode_frame(TlvType.READY, b"\x01")
        self.assertEqual(FrameDecoder().feed(junk + good), [RawText(junk), Frame(TlvType.READY, b"\x01")])


class ParseTest(unittest.TestCase):
    def test_lora_rx(self):
        packet = protocol.parse_lora_rx(struct.pack("<hh", -1015, 75) + b"PING 3")
        self.assertEqual(packet, protocol.LoraPacket(b"PING 3", -101.5, 7.5))

    def test_tx_result_and_ready(self):
        self.assertEqual(protocol.parse_lora_tx_result(struct.pack("<i", -1)), -1)
        self.assertEqual(protocol.parse_ready(b"\x01"), 1)


if __name__ == "__main__":
    unittest.main()
