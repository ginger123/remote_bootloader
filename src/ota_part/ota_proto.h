#pragma once

#include <assert.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Wire format of the OTA protocol between the front unit (ota_part) and the backend, carried as
// LoRa payloads. Mirrored in server/lora_backend/ota_protocol.py; change both together and bump
// OTA_PROTO_VERSION. Described in docs/ota_protocol.md.
//
// Packet (little-endian): ota_proto_hdr_t | type-specific body
// There is no length field: the radio reports the length of the received packet. List packets
// (DATA_SINGLE_LIST_REQ, DATA_RANGE_LIST_REQ) carry as many entries as fit after the fixed part.

// First byte of every packet, so it is also the magic: anything else is dropped.
#define OTA_PROTO_VERSION 1

// A sector is one flash page, written at once. A block is the part of a sector sent in one packet.
#define OTA_PROTO_SECTOR_SIZE       4096
#define OTA_PROTO_BLOCK_SIZE        64
#define OTA_PROTO_BLOCKS_PER_SECTOR (OTA_PROTO_SECTOR_SIZE / OTA_PROTO_BLOCK_SIZE)

#define OTA_PROTO_MAX_IMAGE_SIZE (4 * 1024 * 1024)
#define OTA_PROTO_MAX_SECTORS    (OTA_PROTO_MAX_IMAGE_SIZE / OTA_PROTO_SECTOR_SIZE)
// 65536: a block count or an exclusive range end does not fit a uint16_t, so blocks are uint32_t.
#define OTA_PROTO_MAX_BLOCKS     (OTA_PROTO_MAX_IMAGE_SIZE / OTA_PROTO_BLOCK_SIZE)

// Largest LoRa payload of the SX1262 (LORA_LINK_MAX_PAYLOAD).
#define OTA_PROTO_MAX_PACKET_SIZE 255
#define OTA_PROTO_SHA256_LEN      32

typedef enum {
    OTA_PROTO_TYPE_VERSION_REQ          = 0x01, // front -> back: ota_proto_version_req_t
    OTA_PROTO_TYPE_VERSION_RESP         = 0x02, // back -> front: ota_proto_version_resp_t
    OTA_PROTO_TYPE_DATA_SINGLE_LIST_REQ = 0x03, // front -> back: ota_proto_data_req_t + uint32_t block_num[]
    OTA_PROTO_TYPE_DATA_RANGE_LIST_REQ  = 0x04, // front -> back: ota_proto_data_req_t + ota_proto_block_range_t[]
    OTA_PROTO_TYPE_DATA                 = 0x05, // back -> front: ota_proto_data_t, one per requested block
    OTA_PROTO_TYPE_SECTOR_HASH_REQ      = 0x06, // front -> back: ota_proto_sector_hash_req_t
    OTA_PROTO_TYPE_SECTOR_HASH_RESP     = 0x07, // back -> front: ota_proto_sector_hash_resp_t
    OTA_PROTO_TYPE_UPDATE_COMPLETE      = 0x08, // front -> back: ota_proto_update_complete_t
    OTA_PROTO_TYPE_UPDATE_COMPLETE_ACK  = 0x09, // back -> front: ota_proto_update_complete_t
    OTA_PROTO_TYPE_ABORT                = 0x0A, // back -> front: ota_proto_abort_t, possibly unsolicited
} ota_proto_type_t;

// Status of UPDATE_COMPLETE and UPDATE_COMPLETE_ACK. The list is not final.
typedef enum {
    OTA_PROTO_STATUS_OK = 0,
    OTA_PROTO_STATUS_FAILED = 1,
    OTA_PROTO_STATUS_REFUSED_DOWNGRADE = 2, // the version of VERSION_RESP is older than the front unit's
} ota_proto_status_t;

typedef struct __attribute__((packed)) {
    uint8_t proto_version; // OTA_PROTO_VERSION
    uint8_t type;          // ota_proto_type_t
    uint16_t device_id;    // the front unit that sent the packet or that it is meant for
} ota_proto_hdr_t;
static_assert(4 == sizeof(ota_proto_hdr_t), "ota_proto_hdr_t is part of the wire format");

typedef struct __attribute__((packed)) {
    ota_proto_hdr_t hdr;
    uint32_t current_ver;
} ota_proto_version_req_t;
static_assert(8 == sizeof(ota_proto_version_req_t), "ota_proto_version_req_t is part of the wire format");

// The version the backend offers, whatever the front unit runs; the front unit decides what to do
// with it. The image is padded with 0xFF to num_sectors * OTA_PROTO_SECTOR_SIZE; the SHA256 covers
// the padded image.
typedef struct __attribute__((packed)) {
    ota_proto_hdr_t hdr;
    uint32_t new_ver;
    uint16_t num_sectors;
    uint8_t sha256[OTA_PROTO_SHA256_LEN];
} ota_proto_version_resp_t;
static_assert(42 == sizeof(ota_proto_version_resp_t), "ota_proto_version_resp_t is part of the wire format");

// Fixed part of both DATA_*_LIST_REQ packets; the list follows it.
typedef struct __attribute__((packed)) {
    ota_proto_hdr_t hdr;
    uint32_t ver;
} ota_proto_data_req_t;
static_assert(8 == sizeof(ota_proto_data_req_t), "ota_proto_data_req_t is part of the wire format");

// Entry of DATA_RANGE_LIST_REQ: blocks [start, end).
typedef struct __attribute__((packed)) {
    uint32_t start;
    uint32_t end;
} ota_proto_block_range_t;
static_assert(8 == sizeof(ota_proto_block_range_t), "ota_proto_block_range_t is part of the wire format");

#define OTA_PROTO_SINGLE_LIST_MAX_ENTRIES \
    ((OTA_PROTO_MAX_PACKET_SIZE - sizeof(ota_proto_data_req_t)) / sizeof(uint32_t))
#define OTA_PROTO_RANGE_LIST_MAX_ENTRIES \
    ((OTA_PROTO_MAX_PACKET_SIZE - sizeof(ota_proto_data_req_t)) / sizeof(ota_proto_block_range_t))
static_assert(61 == OTA_PROTO_SINGLE_LIST_MAX_ENTRIES, "mirrored in ota_protocol.py");
static_assert(30 == OTA_PROTO_RANGE_LIST_MAX_ENTRIES, "mirrored in ota_protocol.py");

// The DATA_*_LIST_REQ packets at their largest; only the entries in use are sent.
typedef struct __attribute__((packed)) {
    ota_proto_data_req_t req;
    uint32_t block_num[OTA_PROTO_SINGLE_LIST_MAX_ENTRIES];
} ota_proto_data_single_list_req_t;

typedef struct __attribute__((packed)) {
    ota_proto_data_req_t req;
    ota_proto_block_range_t range[OTA_PROTO_RANGE_LIST_MAX_ENTRIES];
} ota_proto_data_range_list_req_t;

typedef struct __attribute__((packed)) {
    ota_proto_hdr_t hdr;
    uint32_t ver;
    uint32_t block_num;
    uint8_t data[OTA_PROTO_BLOCK_SIZE];
} ota_proto_data_t;
static_assert(76 == sizeof(ota_proto_data_t), "ota_proto_data_t is part of the wire format");

// Sectors [sector_start, sector_end).
typedef struct __attribute__((packed)) {
    ota_proto_hdr_t hdr;
    uint32_t ver;
    uint16_t sector_start;
    uint16_t sector_end;
} ota_proto_sector_hash_req_t;
static_assert(12 == sizeof(ota_proto_sector_hash_req_t), "ota_proto_sector_hash_req_t is part of the wire format");

// crc32 is one zlib/IEEE CRC-32 over all the bytes of sectors [sector_start, sector_end).
typedef struct __attribute__((packed)) {
    ota_proto_hdr_t hdr;
    uint32_t ver;
    uint16_t sector_start;
    uint16_t sector_end;
    uint32_t crc32;
} ota_proto_sector_hash_resp_t;
static_assert(16 == sizeof(ota_proto_sector_hash_resp_t), "ota_proto_sector_hash_resp_t is part of the wire format");

// Used by both UPDATE_COMPLETE and UPDATE_COMPLETE_ACK.
typedef struct __attribute__((packed)) {
    ota_proto_hdr_t hdr;
    uint32_t ver;
    uint8_t status; // ota_proto_status_t
} ota_proto_update_complete_t;
static_assert(9 == sizeof(ota_proto_update_complete_t), "ota_proto_update_complete_t is part of the wire format");

// The backend will not serve the request and the frontend should stop further requests for this version.
// It should be sent as the answer to a data request,
// but it may also arrive unsolicited, so the front unit expects it whenever it waits for a packet.
// The front unit reboots and starts over with a VERSION_REQ.
typedef struct __attribute__((packed)) {
    ota_proto_hdr_t hdr;
    uint32_t ver; // the version whose update is aborted
} ota_proto_abort_t;
static_assert(8 == sizeof(ota_proto_abort_t), "ota_proto_abort_t is part of the wire format");

// Any packet. Receive into raw, check it, then read the member that matches hdr.type: the structs
// are the wire format as they are, so nothing is copied or converted.
typedef union {
    ota_proto_hdr_t hdr;
    ota_proto_version_req_t version_req;
    ota_proto_version_resp_t version_resp;
    ota_proto_data_single_list_req_t data_single_list_req;
    ota_proto_data_range_list_req_t data_range_list_req;
    ota_proto_data_t data;
    ota_proto_sector_hash_req_t sector_hash_req;
    ota_proto_sector_hash_resp_t sector_hash_resp;
    ota_proto_update_complete_t update_complete; // UPDATE_COMPLETE and UPDATE_COMPLETE_ACK
    ota_proto_abort_t abort;
    uint8_t raw[OTA_PROTO_MAX_PACKET_SIZE];
} ota_proto_packet_t;
static_assert(OTA_PROTO_MAX_PACKET_SIZE == sizeof(ota_proto_packet_t), "no packet is larger than a LoRa payload");
static_assert(__ORDER_LITTLE_ENDIAN__ == __BYTE_ORDER__, "the structs are the wire format only on a little-endian CPU");

#ifdef __cplusplus
}
#endif
