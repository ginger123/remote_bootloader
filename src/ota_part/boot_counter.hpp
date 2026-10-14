// Read-only access to the boot counter in the log_append partition.
// Mirrors the bootloader's read/write boot_counter ADT (bootloader_components/boot_counter)
// and uses the same storage format (boot_counter_format.h). Only the bootloader writes it.
#pragma once

#include <cstdint>
#include "esp_err.h"
#include "esp_partition.h"
#include "boot_counter_format.h"

class BootCounter {
public:
    BootCounter() = default;
    BootCounter(const BootCounter&) = delete;
    BootCounter& operator=(const BootCounter&) = delete;

    // Find the partition, then load().
    // ESP_ERR_NOT_FOUND if there is no log_append partition, ESP_ERR_INVALID_SIZE if it is not
    // one sector.
    esp_err_t init();

    // Read the count from flash.
    // ESP_ERR_INVALID_STATE if init() hasn't found the partition, or the sector lacks
    // BOOT_COUNTER_MAGIC (the bootloader has not initialized it).
    // On any error get_count() returns 0.
    esp_err_t load();

    // Boots counted by the bootloader since the sector was last erased, 0..BOOT_COUNTER_CAPACITY.
    uint32_t get_count() const { return count_; }

private:
    const esp_partition_t *partition_ = nullptr;
    uint32_t count_ = 0;
};
