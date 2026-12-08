"""Packets of the OTA protocol between the front unit (ota_part) and the backend. No I/O here.

Mirror of src/ota_part/ota_proto.h; change both together and bump PROTO_VERSION.
Described in docs/ota_protocol.md.

Packet (little-endian): proto_version (1) | type (1) | device_id (2) | type-specific body
There is no length field: a packet is exactly one LoRa payload.
"""
from __future__ import annotations

import enum
import struct
from dataclasses import dataclass
from typing import ClassVar

# First byte of every packet, so it is also the magic: anything else is rejected.
PROTO_VERSION = 1

# A sector is one flash page, written at once. A block is the part of a sector sent in one packet.
SECTOR_SIZE = 4096
BLOCK_SIZE = 64
BLOCKS_PER_SECTOR = SECTOR_SIZE // BLOCK_SIZE

MAX_IMAGE_SIZE = 4 * 1024 * 1024
MAX_SECTORS = MAX_IMAGE_SIZE // SECTOR_SIZE
MAX_BLOCKS = MAX_IMAGE_SIZE // BLOCK_SIZE

MAX_PACKET_SIZE = 255
SHA256_LEN = 32

_HDR = struct.Struct("<BBH")
_U32 = struct.Struct("<I")
_VERSION_RESP = struct.Struct(f"<IH{SHA256_LEN}s")
_RANGE = struct.Struct("<II")
_DATA = struct.Struct(f"<II{BLOCK_SIZE}s")
_SECTOR_HASH_REQ = struct.Struct("<IHH")
_SECTOR_HASH_RESP = struct.Struct("<IHHI")
_UPDATE_COMPLETE = struct.Struct("<IB")

SINGLE_LIST_MAX_ENTRIES = (MAX_PACKET_SIZE - _HDR.size - _U32.size) // _U32.size
RANGE_LIST_MAX_ENTRIES = (MAX_PACKET_SIZE - _HDR.size - _U32.size) // _RANGE.size


class PacketType(enum.IntEnum):
    VERSION_REQ = 0x01  # front -> back
    VERSION_RESP = 0x02  # back -> front
    DATA_SINGLE_LIST_REQ = 0x03  # front -> back
    DATA_RANGE_LIST_REQ = 0x04  # front -> back
    DATA = 0x05  # back -> front, one per requested block
    SECTOR_HASH_REQ = 0x06  # front -> back
    SECTOR_HASH_RESP = 0x07  # back -> front
    UPDATE_COMPLETE = 0x08  # front -> back
    UPDATE_COMPLETE_ACK = 0x09  # back -> front
    ABORT = 0x0A  # back -> front


class Status(enum.IntEnum):
    """Status of UPDATE_COMPLETE and UPDATE_COMPLETE_ACK. The list is not final."""

    OK = 0
    FAILED = 1 # This means that the hash check failed, we need to restart the download from
    # The frontend
    REFUSED_DOWNGRADE = 2  # the version of VERSION_RESP is older than the front unit's


def _unpack_exact(fmt: struct.Struct, body: bytes) -> tuple:
    if len(body) != fmt.size:
        raise ValueError(f"body of {len(body)} bytes, expected {fmt.size}")
    return fmt.unpack(body)


def _unpack_list(fmt: struct.Struct, body: bytes) -> tuple[int, list[tuple]]:
    """Splits the body of a list request into its version and its entries."""
    if len(body) < _U32.size or ((len(body) - _U32.size) % fmt.size) != 0:
        raise ValueError(f"body of {len(body)} bytes is not a version and whole {fmt.size}-byte entries")
    (ver,) = _U32.unpack_from(body)
    return ver, list(fmt.iter_unpack(body[_U32.size:]))


@dataclass(frozen=True)
class VersionReq:
    TYPE: ClassVar[PacketType] = PacketType.VERSION_REQ
    device_id: int
    current_ver: int

    def _body(self) -> bytes:
        return _U32.pack(self.current_ver)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> VersionReq:
        return cls(device_id, *_unpack_exact(_U32, body))


@dataclass(frozen=True)
class VersionResp:
    """The version the backend offers, whatever the front unit runs; the front unit decides.

    sha256 is of the image padded with 0xFF to num_sectors * SECTOR_SIZE.
    """

    TYPE: ClassVar[PacketType] = PacketType.VERSION_RESP
    device_id: int
    new_ver: int
    num_sectors: int
    sha256: bytes = bytes(SHA256_LEN)

    def _body(self) -> bytes:
        if len(self.sha256) != SHA256_LEN:
            raise ValueError(f"sha256 of {len(self.sha256)} bytes, expected {SHA256_LEN}")
        return _VERSION_RESP.pack(self.new_ver, self.num_sectors, self.sha256)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> VersionResp:
        return cls(device_id, *_unpack_exact(_VERSION_RESP, body))


@dataclass(frozen=True)
class DataSingleListReq:
    TYPE: ClassVar[PacketType] = PacketType.DATA_SINGLE_LIST_REQ
    device_id: int
    ver: int
    block_nums: tuple[int, ...]

    def _body(self) -> bytes:
        if len(self.block_nums) > SINGLE_LIST_MAX_ENTRIES:
            raise ValueError(f"{len(self.block_nums)} blocks exceed {SINGLE_LIST_MAX_ENTRIES}")
        return _U32.pack(self.ver) + b"".join(_U32.pack(n) for n in self.block_nums)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> DataSingleListReq:
        ver, entries = _unpack_list(_U32, body)
        return cls(device_id, ver, tuple(n for (n,) in entries))


@dataclass(frozen=True)
class DataRangeListReq:
    """Each range is blocks [start, end)."""

    TYPE: ClassVar[PacketType] = PacketType.DATA_RANGE_LIST_REQ
    device_id: int
    ver: int
    ranges: tuple[tuple[int, int], ...]

    def _body(self) -> bytes:
        if len(self.ranges) > RANGE_LIST_MAX_ENTRIES:
            raise ValueError(f"{len(self.ranges)} ranges exceed {RANGE_LIST_MAX_ENTRIES}")
        return _U32.pack(self.ver) + b"".join(_RANGE.pack(start, end) for start, end in self.ranges)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> DataRangeListReq:
        ver, entries = _unpack_list(_RANGE, body)
        return cls(device_id, ver, tuple(entries))


@dataclass(frozen=True)
class Data:
    TYPE: ClassVar[PacketType] = PacketType.DATA
    device_id: int
    ver: int
    block_num: int
    data: bytes

    def _body(self) -> bytes:
        if len(self.data) != BLOCK_SIZE:
            raise ValueError(f"block of {len(self.data)} bytes, expected {BLOCK_SIZE}")
        return _DATA.pack(self.ver, self.block_num, self.data)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> Data:
        return cls(device_id, *_unpack_exact(_DATA, body))


@dataclass(frozen=True)
class SectorHashReq:
    """Sectors [sector_start, sector_end)."""

    TYPE: ClassVar[PacketType] = PacketType.SECTOR_HASH_REQ
    device_id: int
    ver: int
    sector_start: int
    sector_end: int

    def _body(self) -> bytes:
        return _SECTOR_HASH_REQ.pack(self.ver, self.sector_start, self.sector_end)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> SectorHashReq:
        return cls(device_id, *_unpack_exact(_SECTOR_HASH_REQ, body))


@dataclass(frozen=True)
class SectorHashResp:
    """crc32 is one zlib.crc32 over all the bytes of sectors [sector_start, sector_end)."""

    TYPE: ClassVar[PacketType] = PacketType.SECTOR_HASH_RESP
    device_id: int
    ver: int
    sector_start: int
    sector_end: int
    crc32: int

    def _body(self) -> bytes:
        return _SECTOR_HASH_RESP.pack(self.ver, self.sector_start, self.sector_end, self.crc32)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> SectorHashResp:
        return cls(device_id, *_unpack_exact(_SECTOR_HASH_RESP, body))


@dataclass(frozen=True)
class UpdateComplete:
    """status is left as an int so values of a newer peer can pass through; see Status."""

    TYPE: ClassVar[PacketType] = PacketType.UPDATE_COMPLETE
    device_id: int
    ver: int
    status: int

    def _body(self) -> bytes:
        return _UPDATE_COMPLETE.pack(self.ver, self.status)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> UpdateComplete:
        return cls(device_id, *_unpack_exact(_UPDATE_COMPLETE, body))


@dataclass(frozen=True)
class UpdateCompleteAck(UpdateComplete):
    TYPE: ClassVar[PacketType] = PacketType.UPDATE_COMPLETE_ACK


@dataclass(frozen=True)
class Abort:
    """The backend will not serve the update to ver; the front unit reboots and asks for the version again.

    Send it as the reply to a data request. The front unit also accepts it unsolicited, in any wait.
    """

    TYPE: ClassVar[PacketType] = PacketType.ABORT
    device_id: int
    ver: int

    def _body(self) -> bytes:
        return _U32.pack(self.ver)

    @classmethod
    def _from_body(cls, device_id: int, body: bytes) -> Abort:
        return cls(device_id, *_unpack_exact(_U32, body))


Packet = (
    VersionReq | VersionResp | DataSingleListReq | DataRangeListReq | Data
    | SectorHashReq | SectorHashResp | UpdateComplete | UpdateCompleteAck | Abort
)

_PACKET_CLASSES = {
    cls.TYPE: cls
    for cls in (VersionReq, VersionResp, DataSingleListReq, DataRangeListReq, Data,
                SectorHashReq, SectorHashResp, UpdateComplete, UpdateCompleteAck, Abort)
}


def encode(packet: Packet) -> bytes:
    """Returns the LoRa payload of a packet."""
    return _HDR.pack(PROTO_VERSION, packet.TYPE, packet.device_id) + packet._body()


def decode(payload: bytes) -> Packet:
    """Parses one LoRa payload. Raises ValueError if it is not a valid packet of this protocol version."""
    if len(payload) < _HDR.size:
        raise ValueError(f"payload of {len(payload)} bytes is shorter than the header")
    version, type_, device_id = _HDR.unpack_from(payload)
    if version != PROTO_VERSION:
        raise ValueError(f"protocol version {version}, expected {PROTO_VERSION}")
    cls = _PACKET_CLASSES.get(type_)
    if cls is None:
        raise ValueError(f"unknown packet type 0x{type_:02x}")
    return cls._from_body(device_id, bytes(payload[_HDR.size:]))
