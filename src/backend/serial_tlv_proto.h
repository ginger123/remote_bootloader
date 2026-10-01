#pragma once

#include <assert.h>
#include <stdint.h>

// Wire format of the backend <-> host serial link. Mirrored in server/lora_backend/protocol.py;
// change both together and bump SERIAL_TLV_PROTOCOL_VERSION.
//
// Frame (little-endian): SOF0 SOF1 | type (1) | len (2) | value (len) | crc32 (4)
// The CRC covers type, len and value, and is the zlib/IEEE CRC-32.

#define SERIAL_TLV_PROTOCOL_VERSION 1

#define SERIAL_TLV_SOF0     0xA5
#define SERIAL_TLV_SOF1     0x5A
#define SERIAL_TLV_SOF_SIZE 2
#define SERIAL_TLV_CRC_SIZE 4

// Largest value the host may send: one LoRa payload. Keeps the device's RX buffer small.
#define SERIAL_TLV_RX_MAX_VALUE 255
// Largest value the device sends: one formatted log line.
#define SERIAL_TLV_LOG_BUF_SIZE 8192

typedef enum {
    SERIAL_TLV_TYPE_LORA_TX        = 0x01, // host -> dev: LoRa payload to transmit
    SERIAL_TLV_TYPE_LORA_TX_RESULT = 0x02, // dev -> host: serial_tlv_lora_tx_result_t
    SERIAL_TLV_TYPE_LORA_RX        = 0x03, // dev -> host: serial_tlv_lora_rx_hdr_t + LoRa payload
    SERIAL_TLV_TYPE_LOG            = 0x10, // dev -> host: formatted ESP_LOG text
    SERIAL_TLV_TYPE_READY          = 0x11, // dev -> host: serial_tlv_ready_t, sent once after boot
} serial_tlv_type_t;

typedef struct __attribute__((packed)) {
    uint8_t type;
    uint16_t len;
} serial_tlv_hdr_t;
static_assert(3 == sizeof(serial_tlv_hdr_t), "serial_tlv_hdr_t is part of the wire format");

typedef struct __attribute__((packed)) {
    int32_t err; // esp_err_t of the transmit
} serial_tlv_lora_tx_result_t;
static_assert(4 == sizeof(serial_tlv_lora_tx_result_t), "serial_tlv_lora_tx_result_t is part of the wire format");

typedef struct __attribute__((packed)) {
    int16_t rssi_x10; // 0.1 dBm
    int16_t snr_x10;  // 0.1 dB
} serial_tlv_lora_rx_hdr_t;
static_assert(4 == sizeof(serial_tlv_lora_rx_hdr_t), "serial_tlv_lora_rx_hdr_t is part of the wire format");

typedef struct __attribute__((packed)) {
    uint8_t protocol_version;
} serial_tlv_ready_t;
static_assert(1 == sizeof(serial_tlv_ready_t), "serial_tlv_ready_t is part of the wire format");
