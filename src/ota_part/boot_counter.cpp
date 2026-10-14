#include "boot_counter.hpp"

#include <cinttypes>
#include <cstddef>

#include "esp_check.h"
#include "esp_log.h"

static const char* TAG = "boot_counter";

// The sector is read in chunks of this size, to keep it off the task's stack.
#define READ_CHUNK_SIZE 64

static_assert(BOOT_COUNTER_CAPACITY + 1 == BOOT_COUNTER_SECTOR_SIZE, "the magic is the last byte of the sector");

esp_err_t BootCounter::init() {
  if (nullptr == partition_) {
    const esp_partition_t* partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, static_cast<esp_partition_subtype_t>(BOOT_COUNTER_PARTITION_SUBTYPE),
        BOOT_COUNTER_PARTITION);
    if (nullptr == partition) {
      ESP_LOGE(TAG, "no partition %s", BOOT_COUNTER_PARTITION);
      return ESP_ERR_NOT_FOUND;
    }
    if (BOOT_COUNTER_SECTOR_SIZE != partition->size) {
      ESP_LOGE(TAG, "%s is 0x%" PRIx32 " bytes, want 0x%x", BOOT_COUNTER_PARTITION, partition->size,
               BOOT_COUNTER_SECTOR_SIZE);
      return ESP_ERR_INVALID_SIZE;
    }
    partition_ = partition;
  }
  return load();
}

esp_err_t BootCounter::load() {
  count_ = 0;
  if (nullptr == partition_) {
    return ESP_ERR_INVALID_STATE;
  }

  uint8_t magic = 0;
  ESP_RETURN_ON_ERROR(esp_partition_read(partition_, BOOT_COUNTER_MAGIC_OFFSET, &magic, sizeof(magic)), TAG,
                      "reading the magic failed");
  if (BOOT_COUNTER_MAGIC != magic) {
    ESP_LOGW(TAG, "%s not initialized by the bootloader", BOOT_COUNTER_PARTITION);
    return ESP_ERR_INVALID_STATE;
  }

  uint32_t count = 0;
  bool run_ended = false;
  while (!run_ended && (count < BOOT_COUNTER_CAPACITY)) {
    uint8_t chunk[READ_CHUNK_SIZE];
    size_t len = BOOT_COUNTER_CAPACITY - count;
    if (len > sizeof(chunk)) {
      len = sizeof(chunk);
    }
    ESP_RETURN_ON_ERROR(esp_partition_read(partition_, count, chunk, len), TAG, "reading the sector failed");
    for (size_t i = 0; i < len; i++) {
      if (BOOT_COUNTER_MARK != chunk[i]) {
        run_ended = true;
        break;
      }
      count++;
    }
  }
  count_ = count;
  return ESP_OK;
}
