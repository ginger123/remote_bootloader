// Read-only access to the OTA state stored by ota_part in the nvs_ota partition.
// Bootloader side: no malloc, no writes. ota_part owns writing these keys.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Storage format, shared with the ota_part writer.
#define NV_STATE_PARTITION          "nvs_ota"
#define NV_STATE_NAMESPACE          "ota_state"
#define NV_STATE_KEY_IS_INITIALIZED "is_initialized" // u8, 1 once ota_part initialized the NVS
#define NV_STATE_KEY_IN_UPDATE      "in_update"      // u8, 0/1
#define NV_STATE_KEY_VER_NUMBER     "ver_number"     // u32
#define NV_STATE_KEY_SHA256         "sha256"         // str, 64 hex chars
#define NV_STATE_KEY_SECTOR_NUM     "sector_num"     // u32
#define NV_STATE_KEY_TOTAL_SECTORS  "total_sectors"  // u32

#define NV_STATE_SHA256_LEN 32

typedef struct nv_state nv_state_t;

/**
 * @brief Read the OTA state from the nvs_ota partition.
 *
 * The state lives in module-owned static storage; *out_state always points to it,
 * even on error. On any error the state holds defaults (all zero, not in update).
 *
 * @return
 * - ESP_OK: all values were read and are valid.
 * - ESP_ERR_NVS_NOT_INITIALIZED: ota_part hasn't initialized nvs_ota (is_initialized
 *   missing or not 1). The state is invalid and must not be used.
 * - ESP_ERR_INVALID_ARG: out_state is NULL.
 * - ESP_ERR_INVALID_SIZE / ESP_ERR_INVALID_STATE: the stored SHA256 isn't 64 hex chars.
 * - Other: a key is missing / has the wrong type, or nvs_bootloader_read() failed.
 */
esp_err_t nv_state_load(const nv_state_t **out_state);

bool nv_state_is_in_update(const nv_state_t *state);
uint32_t nv_state_get_ver_number(const nv_state_t *state);
// Points to NV_STATE_SHA256_LEN bytes.
const uint8_t *nv_state_get_sha256(const nv_state_t *state);
uint32_t nv_state_get_sector_num(const nv_state_t *state);
uint32_t nv_state_get_total_sectors(const nv_state_t *state);

#ifdef __cplusplus
}
#endif
