// Read/write access to the OTA state in the nvs_ota partition.
// Mirrors the bootloader's read-only nv_state ADT (bootloader_components/nv_state)
// and uses the same storage format (nv_state_format.h).
#pragma once

#include <cstdint>
#include "esp_err.h"
#include "nvs.h"
#include "nv_state_format.h"

class NvState {
public:
	NvState() = default;
	~NvState();
	NvState(const NvState&) = delete;
	NvState& operator=(const NvState&) = delete;

	// Init the partition, open it read-write, write defaults and is_initialized
	// if it was never initialized, then load().
	esp_err_t init();

	// Same checks and return codes as nv_state_load() in the bootloader:
	// ESP_ERR_NVS_NOT_INITIALIZED if is_initialized is missing or not 1,
	// the key's error if one is missing / has the wrong type,
	// ESP_ERR_INVALID_SIZE / ESP_ERR_INVALID_STATE for a bad SHA256.
	// On any error the getters return defaults.
	esp_err_t load();

	bool is_in_update() const { return in_update_; }
	uint32_t get_ver_number() const { return ver_number_; }
	// Points to NV_STATE_SHA256_LEN bytes.
	const uint8_t* get_sha256() const { return sha256_; }
	uint32_t get_sector_num() const { return sector_num_; }
	uint32_t get_total_sectors() const { return total_sectors_; }

	// Write-through: each setter writes to NVS immediately and updates the
	// cached value on success. Call commit() after a group of writes.
	// Return ESP_ERR_INVALID_STATE if init() hasn't succeeded.
	esp_err_t set_in_update(bool in_update);
	esp_err_t set_ver_number(uint32_t ver_number);
	esp_err_t set_sha256(const uint8_t sha256[NV_STATE_SHA256_LEN]);
	esp_err_t set_sector_num(uint32_t sector_num);
	esp_err_t set_total_sectors(uint32_t total_sectors);
	esp_err_t commit();

private:
	void reset_to_defaults();
	esp_err_t write_defaults();

	nvs_handle_t handle_ = 0;
	bool open_ = false;

	bool in_update_ = false;
	uint32_t ver_number_ = 0;
	uint8_t sha256_[NV_STATE_SHA256_LEN] = {};
	uint32_t sector_num_ = 0;
	uint32_t total_sectors_ = 0;
};
