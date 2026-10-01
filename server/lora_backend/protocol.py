"""TLV framing of the backend <-> host serial link. No I/O here.

Mirror of src/backend/serial_tlv_proto.h; change both together and bump PROTOCOL_VERSION.

Frame (little-endian): SOF (2) | type (1) | len (2) | value (len) | crc32 (4)
The CRC covers type, len and value.
"""
from __future__ import annotations

import enum
import struct
import zlib
from dataclasses import dataclass

PROTOCOL_VERSION = 1

SOF = b"\xa5\x5a"
# Largest value the device sends (one log line) / accepts (one LoRa payload).
MAX_VALUE_LEN = 8192
MAX_LORA_PAYLOAD = 255

_HDR = struct.Struct("<BH")
_CRC = struct.Struct("<I")
_LORA_RX_HDR = struct.Struct("<hh")
_LORA_TX_RESULT = struct.Struct("<i")
_READY = struct.Struct("<B")
_HEAD_LEN = len(SOF) + _HDR.size


class TlvType(enum.IntEnum):
    LORA_TX = 0x01  # host -> dev: LoRa payload to transmit
    LORA_TX_RESULT = 0x02  # dev -> host: int32 esp_err_t
    LORA_RX = 0x03  # dev -> host: int16 rssi_x10, int16 snr_x10, LoRa payload
    LOG = 0x10  # dev -> host: formatted ESP_LOG text
    READY = 0x11  # dev -> host: uint8 protocol version, sent once after boot


@dataclass(frozen=True)
class Frame:
    """A CRC-checked frame. type is left as an int so unknown types can pass through."""

    type: int
    value: bytes


@dataclass(frozen=True)
class RawText:
    """Bytes that were not part of a frame: boot ROM / bootloader output, panics, line noise."""

    data: bytes


@dataclass(frozen=True)
class LoraPacket:
    payload: bytes
    rssi_dbm: float
    snr_db: float


def encode_frame(type_: int, value: bytes = b"") -> bytes:
    if len(value) > MAX_VALUE_LEN:
        raise ValueError(f"value of {len(value)} bytes exceeds {MAX_VALUE_LEN}")
    body = _HDR.pack(type_, len(value)) + bytes(value)
    return SOF + body + _CRC.pack(zlib.crc32(body))


def parse_lora_rx(value: bytes) -> LoraPacket:
    rssi_x10, snr_x10 = _LORA_RX_HDR.unpack_from(value)
    return LoraPacket(bytes(value[_LORA_RX_HDR.size:]), rssi_x10 / 10.0, snr_x10 / 10.0)


def parse_lora_tx_result(value: bytes) -> int:
    """Returns the device's esp_err_t (0 is ESP_OK)."""
    return _LORA_TX_RESULT.unpack_from(value)[0]


def parse_ready(value: bytes) -> int:
    """Returns the device's protocol version."""
    return _READY.unpack_from(value)[0]


class FrameDecoder:
    """Turns a byte stream into Frame and RawText items, resyncing on the SOF marker."""

    def __init__(self) -> None:
        self._buf = bytearray()

    def feed(self, data: bytes) -> list[Frame | RawText]:
        self._buf += data
        items: list[Frame | RawText] = []
        raw = bytearray()

        def flush_raw() -> None:
            if raw:
                items.append(RawText(bytes(raw)))
                raw.clear()

        buf = self._buf
        while buf:
            start = buf.find(SOF)
            if start < 0:
                # Keep a trailing SOF[0]: the rest of the marker may be in the next read.
                keep = 1 if buf[-1] == SOF[0] else 0
                raw += buf[: len(buf) - keep]
                del buf[: len(buf) - keep]
                break
            raw += buf[:start]
            del buf[:start]

            if len(buf) < _HEAD_LEN:
                break
            type_, length = _HDR.unpack_from(buf, len(SOF))
            end = _HEAD_LEN + length
            if length <= MAX_VALUE_LEN:
                if len(buf) < end + _CRC.size:
                    break
                (crc,) = _CRC.unpack_from(buf, end)
                if crc == zlib.crc32(bytes(buf[len(SOF):end])):
                    flush_raw()
                    items.append(Frame(type_, bytes(buf[_HEAD_LEN:end])))
                    del buf[: end + _CRC.size]
                    continue
            # Not a frame after all: step past this marker and look for the next one.
            raw += buf[:1]
            del buf[:1]

        flush_raw()
        return items
