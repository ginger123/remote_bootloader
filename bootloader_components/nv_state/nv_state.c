#include <string.h>
#include "esp_log.h"
#include "nvs_bootloader.h"
#include "nv_state.h"

static const char *TAG = "nv_state";

_Static_assert(NV_STATE_SHA256_WORDS * sizeof(uint64_t) == NV_STATE_SHA256_LEN, "the SHA256 is stored as u64 words");

struct nv_state {
    bool is_in_update;
    uint32_t ver_number;
    uint8_t sha256[NV_STATE_SHA256_LEN];
    uint32_t sector_num;
    uint32_t total_sectors;
};

// Single instance: no malloc in the bootloader.
static struct nv_state s_state;

// Indices into the read list built by nv_state_load().
enum {
    ENTRY_IS_INITIALIZED,
    ENTRY_IN_UPDATE,
    ENTRY_VER_NUMBER,
    ENTRY_SHA256_0, // the NV_STATE_SHA256_WORDS words follow each other
    ENTRY_SHA256_1,
    ENTRY_SHA256_2,
    ENTRY_SHA256_3,
    ENTRY_SECTOR_NUM,
    ENTRY_TOTAL_SECTORS,
    ENTRY_COUNT,
};

esp_err_t nv_state_load(const nv_state_t **out_state)
{
    if (out_state == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(&s_state, 0, sizeof(s_state));
    *out_state = &s_state;

    nvs_bootloader_read_list_t list[ENTRY_COUNT] = {
        [ENTRY_IS_INITIALIZED] = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_IS_INITIALIZED, .value_type = NVS_TYPE_U8 },
        [ENTRY_IN_UPDATE]      = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_IN_UPDATE,      .value_type = NVS_TYPE_U8 },
        [ENTRY_VER_NUMBER]     = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_VER_NUMBER,     .value_type = NVS_TYPE_U32 },
        [ENTRY_SHA256_0]       = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_SHA256_0,       .value_type = NVS_TYPE_U64 },
        [ENTRY_SHA256_1]       = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_SHA256_1,       .value_type = NVS_TYPE_U64 },
        [ENTRY_SHA256_2]       = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_SHA256_2,       .value_type = NVS_TYPE_U64 },
        [ENTRY_SHA256_3]       = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_SHA256_3,       .value_type = NVS_TYPE_U64 },
        [ENTRY_SECTOR_NUM]     = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_SECTOR_NUM,     .value_type = NVS_TYPE_U32 },
        [ENTRY_TOTAL_SECTORS]  = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_TOTAL_SECTORS,  .value_type = NVS_TYPE_U32 },
    };

    esp_err_t err = nvs_bootloader_read(NV_STATE_PARTITION, ENTRY_COUNT, list);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read partition %s: 0x%x", NV_STATE_PARTITION, err);
        return err;
    }

    if (list[ENTRY_IS_INITIALIZED].result_code != ESP_OK ||
        list[ENTRY_IS_INITIALIZED].value.u8_val != NV_STATE_FORMAT_VERSION) {
        ESP_LOGW(TAG, "%s not initialized by ota_part, state is invalid", NV_STATE_PARTITION);
        return ESP_ERR_NVS_NOT_INITIALIZED;
    }

    for (int i = 0; i < ENTRY_COUNT; i++) {
        if (list[i].result_code != ESP_OK) {
            ESP_LOGE(TAG, "Failed to read key %s: 0x%x", list[i].key_name, list[i].result_code);
            if (err == ESP_OK) {
                err = list[i].result_code;
            }
        }
    }
    if (err != ESP_OK) {
        return err;
    }

    for (int i = 0; i < NV_STATE_SHA256_WORDS; i++) {
        memcpy(s_state.sha256 + i * sizeof(uint64_t), &list[ENTRY_SHA256_0 + i].value.u64_val, sizeof(uint64_t));
    }
    s_state.is_in_update = list[ENTRY_IN_UPDATE].value.u8_val != 0;
    s_state.ver_number = list[ENTRY_VER_NUMBER].value.u32_val;
    s_state.sector_num = list[ENTRY_SECTOR_NUM].value.u32_val;
    s_state.total_sectors = list[ENTRY_TOTAL_SECTORS].value.u32_val;
    return ESP_OK;
}

bool nv_state_is_in_update(const nv_state_t *state)
{
    return state->is_in_update;
}

uint32_t nv_state_get_ver_number(const nv_state_t *state)
{
    return state->ver_number;
}

const uint8_t *nv_state_get_sha256(const nv_state_t *state)
{
    return state->sha256;
}

uint32_t nv_state_get_sector_num(const nv_state_t *state)
{
    return state->sector_num;
}

uint32_t nv_state_get_total_sectors(const nv_state_t *state)
{
    return state->total_sectors;
}
