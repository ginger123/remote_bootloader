// Storage format of the OTA state in the nvs_ota partition.
// Shared by the bootloader reader (nv_state.h) and the ota_part NvState class.
#pragma once

#define NV_STATE_PARTITION          "nvs_ota"
#define NV_STATE_NAMESPACE          "ota_state"
#define NV_STATE_KEY_IS_INITIALIZED "is_initialized" // u8, NV_STATE_FORMAT_VERSION once ota_part wrote the keys
#define NV_STATE_KEY_IN_UPDATE      "in_update"      // u8, 0/1
#define NV_STATE_KEY_VER_NUMBER     "ver_number"     // u32
// The SHA256 is NV_STATE_SHA256_WORDS u64 keys, word i holding bytes [8 * i, 8 * i + 8) in memory
// order. It must not be one string: nvs_bootloader_read() (ESP-IDF v5.5.3) fails to read a string
// whose entry follows an erased entry, which is where NVS leaves it once an earlier key is rewritten.
// Only single-entry types (u8..u64) are safe to read from the bootloader.
#define NV_STATE_KEY_SHA256_0       "sha256_0"       // u64
#define NV_STATE_KEY_SHA256_1       "sha256_1"       // u64
#define NV_STATE_KEY_SHA256_2       "sha256_2"       // u64
#define NV_STATE_KEY_SHA256_3       "sha256_3"       // u64
#define NV_STATE_KEY_SECTOR_NUM     "sector_num"     // u32
#define NV_STATE_KEY_TOTAL_SECTORS  "total_sectors"  // u32

// Value of is_initialized. A partition with another value is written anew with defaults.
// 1: the SHA256 was the string key "sha256" (64 hex chars).
#define NV_STATE_FORMAT_VERSION 2

#define NV_STATE_SHA256_LEN   32
#define NV_STATE_SHA256_WORDS 4
// Unit of sector_num and total_sectors. The SHA256 covers total_sectors of this size.
#define NV_STATE_SECTOR_SIZE 4096
