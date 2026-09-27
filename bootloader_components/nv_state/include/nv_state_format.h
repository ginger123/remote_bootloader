// Storage format of the OTA state in the nvs_ota partition.
// Shared by the bootloader reader (nv_state.h) and the ota_part NvState class.
#pragma once

#define NV_STATE_PARTITION          "nvs_ota"
#define NV_STATE_NAMESPACE          "ota_state"
#define NV_STATE_KEY_IS_INITIALIZED "is_initialized" // u8, 1 once ota_part initialized the NVS
#define NV_STATE_KEY_IN_UPDATE      "in_update"      // u8, 0/1
#define NV_STATE_KEY_VER_NUMBER     "ver_number"     // u32
#define NV_STATE_KEY_SHA256         "sha256"         // str, 64 hex chars
#define NV_STATE_KEY_SECTOR_NUM     "sector_num"     // u32
#define NV_STATE_KEY_TOTAL_SECTORS  "total_sectors"  // u32

#define NV_STATE_SHA256_LEN 32
