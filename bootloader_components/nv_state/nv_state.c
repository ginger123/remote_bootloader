#include <string.h>
#include "esp_log.h"
#include "nvs_bootloader.h"
#include "nv_state.h"

static const char *TAG = "nv_state";

#define SHA256_HEX_LEN (NV_STATE_SHA256_LEN * 2)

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
    ENTRY_SHA256,
    ENTRY_SECTOR_NUM,
    ENTRY_TOTAL_SECTORS,
    ENTRY_COUNT,
};

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static esp_err_t decode_sha256(const char *hex, uint8_t out[NV_STATE_SHA256_LEN])
{
    if (strlen(hex) != SHA256_HEX_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }
    for (int i = 0; i < NV_STATE_SHA256_LEN; i++) {
        int hi = hex_nibble(hex[2 * i]);
        int lo = hex_nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return ESP_ERR_INVALID_STATE;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return ESP_OK;
}

esp_err_t nv_state_load(const nv_state_t **out_state)
{
    if (out_state == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(&s_state, 0, sizeof(s_state));
    *out_state = &s_state;

    char sha256_hex[SHA256_HEX_LEN + 1] = {0};
    nvs_bootloader_read_list_t list[ENTRY_COUNT] = {
        [ENTRY_IS_INITIALIZED] = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_IS_INITIALIZED, .value_type = NVS_TYPE_U8 },
        [ENTRY_IN_UPDATE]      = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_IN_UPDATE,      .value_type = NVS_TYPE_U8 },
        [ENTRY_VER_NUMBER]     = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_VER_NUMBER,     .value_type = NVS_TYPE_U32 },
        [ENTRY_SHA256]         = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_SHA256,         .value_type = NVS_TYPE_STR,
                                   .value.str_val = { .buff_ptr = sha256_hex, .buff_len = sizeof(sha256_hex) } },
        [ENTRY_SECTOR_NUM]     = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_SECTOR_NUM,     .value_type = NVS_TYPE_U32 },
        [ENTRY_TOTAL_SECTORS]  = { .namespace_name = NV_STATE_NAMESPACE, .key_name = NV_STATE_KEY_TOTAL_SECTORS,  .value_type = NVS_TYPE_U32 },
    };

    esp_err_t err = nvs_bootloader_read(NV_STATE_PARTITION, ENTRY_COUNT, list);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read partition %s: 0x%x", NV_STATE_PARTITION, err);
        return err;
    }

    if (list[ENTRY_IS_INITIALIZED].result_code != ESP_OK || list[ENTRY_IS_INITIALIZED].value.u8_val != 1) {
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
    // TODO: make this prettier
    if (err == ESP_OK) {
        err = decode_sha256(sha256_hex, s_state.sha256);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Invalid %s value: 0x%x", NV_STATE_KEY_SHA256, err);
        }
    }
    if (err != ESP_OK) {
        memset(&s_state, 0, sizeof(s_state));
        return err;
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
