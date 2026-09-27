#include "nv_state.hpp"

#include <cstring>
#include "esp_log.h"
#include "nvs_flash.h"

static const char *TAG = "nv_state";

static constexpr size_t SHA256_HEX_LEN = NV_STATE_SHA256_LEN * 2;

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

// Same rules as decode_sha256() in the bootloader's nv_state.c.
static esp_err_t decode_sha256(const char *hex, uint8_t out[NV_STATE_SHA256_LEN])
{
	if (strlen(hex) != SHA256_HEX_LEN) {
		return ESP_ERR_INVALID_SIZE;
	}
	for (size_t i = 0; i < NV_STATE_SHA256_LEN; i++) {
		int hi = hex_nibble(hex[2 * i]);
		int lo = hex_nibble(hex[2 * i + 1]);
		if (hi < 0 || lo < 0) {
			return ESP_ERR_INVALID_STATE;
		}
		out[i] = static_cast<uint8_t>((hi << 4) | lo);
	}
	return ESP_OK;
}

static void encode_sha256(const uint8_t sha256[NV_STATE_SHA256_LEN], char out[SHA256_HEX_LEN + 1])
{
	static const char digits[] = "0123456789abcdef";
	for (size_t i = 0; i < NV_STATE_SHA256_LEN; i++) {
		out[2 * i] = digits[sha256[i] >> 4];
		out[2 * i + 1] = digits[sha256[i] & 0x0f];
	}
	out[SHA256_HEX_LEN] = '\0';
}

// Keeps the first error, logging each failed key.
static void note_error(esp_err_t *first_err, esp_err_t err, const char *key)
{
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "Failed to read key %s: %s", key, esp_err_to_name(err));
		if (*first_err == ESP_OK) {
			*first_err = err;
		}
	}
}

NvState::~NvState()
{
	if (open_) {
		nvs_close(handle_);
	}
}

void NvState::reset_to_defaults()
{
	in_update_ = false;
	ver_number_ = 0;
	memset(sha256_, 0, sizeof(sha256_));
	sector_num_ = 0;
	total_sectors_ = 0;
}

esp_err_t NvState::init()
{
	if (open_) {
		return load();
	}

	esp_err_t err = nvs_flash_init_partition(NV_STATE_PARTITION);
	if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		ESP_LOGW(TAG, "Erasing %s: %s", NV_STATE_PARTITION, esp_err_to_name(err));
		err = nvs_flash_erase_partition(NV_STATE_PARTITION);
		if (err == ESP_OK) {
			err = nvs_flash_init_partition(NV_STATE_PARTITION);
		}
	}
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "Failed to init partition %s: %s", NV_STATE_PARTITION, esp_err_to_name(err));
		return err;
	}

	err = nvs_open_from_partition(NV_STATE_PARTITION, NV_STATE_NAMESPACE, NVS_READWRITE, &handle_);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "Failed to open %s/%s: %s", NV_STATE_PARTITION, NV_STATE_NAMESPACE, esp_err_to_name(err));
		return err;
	}
	open_ = true;

	uint8_t is_initialized = 0;
	if (nvs_get_u8(handle_, NV_STATE_KEY_IS_INITIALIZED, &is_initialized) != ESP_OK || is_initialized != 1) {
		ESP_LOGI(TAG, "%s not initialized, writing defaults", NV_STATE_PARTITION);
		err = write_defaults();
		if (err != ESP_OK) {
			ESP_LOGE(TAG, "Failed to write defaults: %s", esp_err_to_name(err));
			return err;
		}
	}
	return load();
}

// is_initialized is written last, so a power loss midway leaves the state
// marked as not initialized instead of half valid.
esp_err_t NvState::write_defaults()
{
	const uint8_t zero_sha256[NV_STATE_SHA256_LEN] = {};
	esp_err_t err;
	if ((err = set_in_update(false)) != ESP_OK ||
	    (err = set_ver_number(0)) != ESP_OK ||
	    (err = set_sha256(zero_sha256)) != ESP_OK ||
	    (err = set_sector_num(0)) != ESP_OK ||
	    (err = set_total_sectors(0)) != ESP_OK ||
	    (err = nvs_set_u8(handle_, NV_STATE_KEY_IS_INITIALIZED, 1)) != ESP_OK) {
		return err;
	}
	return commit();
}

esp_err_t NvState::load()
{
	reset_to_defaults();
	if (!open_) {
		return ESP_ERR_INVALID_STATE;
	}

	uint8_t is_initialized = 0;
	esp_err_t err = nvs_get_u8(handle_, NV_STATE_KEY_IS_INITIALIZED, &is_initialized);
	if (err != ESP_OK || is_initialized != 1) {
		ESP_LOGW(TAG, "%s not initialized, state is invalid", NV_STATE_PARTITION);
		return ESP_ERR_NVS_NOT_INITIALIZED;
	}

	uint8_t in_update = 0;
	uint32_t ver_number = 0;
	uint32_t sector_num = 0;
	uint32_t total_sectors = 0;
	char sha256_hex[SHA256_HEX_LEN + 1] = {};
	size_t sha256_hex_len = sizeof(sha256_hex);

	note_error(&err, nvs_get_u8(handle_, NV_STATE_KEY_IN_UPDATE, &in_update), NV_STATE_KEY_IN_UPDATE);
	note_error(&err, nvs_get_u32(handle_, NV_STATE_KEY_VER_NUMBER, &ver_number), NV_STATE_KEY_VER_NUMBER);
	note_error(&err, nvs_get_str(handle_, NV_STATE_KEY_SHA256, sha256_hex, &sha256_hex_len), NV_STATE_KEY_SHA256);
	note_error(&err, nvs_get_u32(handle_, NV_STATE_KEY_SECTOR_NUM, &sector_num), NV_STATE_KEY_SECTOR_NUM);
	note_error(&err, nvs_get_u32(handle_, NV_STATE_KEY_TOTAL_SECTORS, &total_sectors), NV_STATE_KEY_TOTAL_SECTORS);
	if (err == ESP_OK) {
		err = decode_sha256(sha256_hex, sha256_);
		if (err != ESP_OK) {
			ESP_LOGE(TAG, "Invalid %s value: %s", NV_STATE_KEY_SHA256, esp_err_to_name(err));
		}
	}
	if (err != ESP_OK) {
		reset_to_defaults();
		return err;
	}

	in_update_ = in_update != 0;
	ver_number_ = ver_number;
	sector_num_ = sector_num;
	total_sectors_ = total_sectors;
	return ESP_OK;
}

esp_err_t NvState::set_in_update(bool in_update)
{
	if (!open_) {
		return ESP_ERR_INVALID_STATE;
	}
	esp_err_t err = nvs_set_u8(handle_, NV_STATE_KEY_IN_UPDATE, in_update ? 1 : 0);
	if (err == ESP_OK) {
		in_update_ = in_update;
	}
	return err;
}

esp_err_t NvState::set_ver_number(uint32_t ver_number)
{
	if (!open_) {
		return ESP_ERR_INVALID_STATE;
	}
	esp_err_t err = nvs_set_u32(handle_, NV_STATE_KEY_VER_NUMBER, ver_number);
	if (err == ESP_OK) {
		ver_number_ = ver_number;
	}
	return err;
}

esp_err_t NvState::set_sha256(const uint8_t sha256[NV_STATE_SHA256_LEN])
{
	if (!open_) {
		return ESP_ERR_INVALID_STATE;
	}
	char sha256_hex[SHA256_HEX_LEN + 1];
	encode_sha256(sha256, sha256_hex);
	esp_err_t err = nvs_set_str(handle_, NV_STATE_KEY_SHA256, sha256_hex);
	if (err == ESP_OK) {
		memcpy(sha256_, sha256, NV_STATE_SHA256_LEN);
	}
	return err;
}

esp_err_t NvState::set_sector_num(uint32_t sector_num)
{
	if (!open_) {
		return ESP_ERR_INVALID_STATE;
	}
	esp_err_t err = nvs_set_u32(handle_, NV_STATE_KEY_SECTOR_NUM, sector_num);
	if (err == ESP_OK) {
		sector_num_ = sector_num;
	}
	return err;
}

esp_err_t NvState::set_total_sectors(uint32_t total_sectors)
{
	if (!open_) {
		return ESP_ERR_INVALID_STATE;
	}
	esp_err_t err = nvs_set_u32(handle_, NV_STATE_KEY_TOTAL_SECTORS, total_sectors);
	if (err == ESP_OK) {
		total_sectors_ = total_sectors;
	}
	return err;
}

esp_err_t NvState::commit()
{
	if (!open_) {
		return ESP_ERR_INVALID_STATE;
	}
	return nvs_commit(handle_);
}
