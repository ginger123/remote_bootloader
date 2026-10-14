#include "boot_counter.h"

#include <inttypes.h>
#include <stdbool.h>
#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "bootloader_flash_priv.h"

static const char *TAG = "boot_counter";

// bootloader_flash_write() takes only word aligned addresses and sizes.
#define FLASH_WORD_SIZE sizeof(uint32_t)

_Static_assert(0 == BOOT_COUNTER_SECTOR_SIZE % FLASH_WORD_SIZE, "the sector is written word by word");
_Static_assert(BOOT_COUNTER_CAPACITY + 1 == BOOT_COUNTER_SECTOR_SIZE, "the magic is the last byte of the sector");
_Static_assert(BOOT_COUNTER_MAGIC != BOOT_COUNTER_ERASED, "an erased sector must read as not initialized");
_Static_assert(BOOT_COUNTER_MARK != BOOT_COUNTER_ERASED, "a counted slot must differ from a free one");

struct boot_counter {
    uint32_t address;   // flash offset of the sector
    uint32_t count;
    bool has_free_slot; // slot `count` exists and is erased
    bool is_ready;      // boot_counter_init() succeeded
};

// Single instance: no malloc in the bootloader.
static struct boot_counter s_counter;

// Reads the count from flash. A sector without the magic is reported as not initialized, count 0.
static esp_err_t load(struct boot_counter *counter, bool *is_initialized)
{
    counter->count = 0;
    counter->has_free_slot = false;

    const uint8_t *sector = bootloader_mmap(counter->address, BOOT_COUNTER_SECTOR_SIZE);
    if (NULL == sector) {
        ESP_LOGE(TAG, "mmap of 0x%" PRIx32 " failed", counter->address);
        return ESP_FAIL;
    }
    *is_initialized = (BOOT_COUNTER_MAGIC == sector[BOOT_COUNTER_MAGIC_OFFSET]);
    if (*is_initialized) {
        uint32_t count = 0;
        while ((count < BOOT_COUNTER_CAPACITY) && (BOOT_COUNTER_MARK == sector[count])) {
            count++;
        }
        counter->count = count;
        // Note that this means that if a write failed and accidentally wrote an un-approved value
        // such as 0x02. The next time we increment will force a format
        counter->has_free_slot = (count < BOOT_COUNTER_CAPACITY) && (BOOT_COUNTER_ERASED == sector[count]);
    }
    bootloader_munmap(sector);
    return ESP_OK;
}

// Writes the one byte at offset. The rest of its word is written as BOOT_COUNTER_ERASED, which
// leaves those bytes as they are: programming NOR flash can only clear bits.
static esp_err_t write_byte(const struct boot_counter *counter, uint32_t offset, uint8_t value)
{
    uint32_t word; // a uint32_t for the alignment bootloader_flash_write() asks of its source
    memset(&word, BOOT_COUNTER_ERASED, sizeof(word));
    ((uint8_t *)&word)[offset % FLASH_WORD_SIZE] = value;
    return bootloader_flash_write(counter->address + offset - offset % FLASH_WORD_SIZE, &word, sizeof(word), false);
}

// Erases the sector and marks it initialized. The magic is written after the erase, so a power
// loss in between leaves a sector that the next boot initializes again.
static esp_err_t format_and_load(struct boot_counter *counter)
{
    ESP_RETURN_ON_ERROR(bootloader_flash_erase_range(counter->address, BOOT_COUNTER_SECTOR_SIZE), TAG, "erase failed");
    ESP_RETURN_ON_ERROR(write_byte(counter, BOOT_COUNTER_MAGIC_OFFSET, BOOT_COUNTER_MAGIC), TAG, "magic write failed");

    bool is_initialized = false;
    ESP_RETURN_ON_ERROR(load(counter, &is_initialized), TAG, "read failed");
    if (!is_initialized || (0 != counter->count) || !counter->has_free_slot) {
        ESP_LOGE(TAG, "sector not empty after erase");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t boot_counter_init(boot_counter_t **out_counter)
{
    if (NULL == out_counter) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(&s_counter, 0, sizeof(s_counter));
    *out_counter = &s_counter;

    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)BOOT_COUNTER_PARTITION_SUBTYPE, BOOT_COUNTER_PARTITION);
    if (NULL == partition) {
        ESP_LOGE(TAG, "no partition %s", BOOT_COUNTER_PARTITION);
        return ESP_ERR_NOT_FOUND;
    }
    if (BOOT_COUNTER_SECTOR_SIZE != partition->size) {
        ESP_LOGE(TAG, "%s is 0x%" PRIx32 " bytes, want 0x%x", BOOT_COUNTER_PARTITION, partition->size,
                 BOOT_COUNTER_SECTOR_SIZE);
        return ESP_ERR_INVALID_SIZE;
    }
    s_counter.address = partition->address;

    bool is_initialized = false;
    ESP_RETURN_ON_ERROR(load(&s_counter, &is_initialized), TAG, "read failed");
    if (!is_initialized) {
        ESP_LOGW(TAG, "%s not initialized, erasing", BOOT_COUNTER_PARTITION);
        ESP_RETURN_ON_ERROR(format_and_load(&s_counter), TAG, "init failed");
    }
    s_counter.is_ready = true;
    return ESP_OK;
}

uint32_t boot_counter_get_count(const boot_counter_t *counter)
{
    return counter->count;
}

esp_err_t boot_counter_increment(boot_counter_t *counter)
{
    if ((NULL == counter) || !counter->is_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!counter->has_free_slot) {
        ESP_LOGI(TAG, "wrap around boot_counter re-formatting");
        ESP_RETURN_ON_ERROR(format_and_load(counter), TAG, "wrap around failed");
    }

    const uint32_t new_count = counter->count + 1;
    ESP_RETURN_ON_ERROR(write_byte(counter, counter->count, BOOT_COUNTER_MARK), TAG, "write failed");

    // The count reported from here on is the one in flash, as ota_part will read it.
    bool is_initialized = false;
    ESP_RETURN_ON_ERROR(load(counter, &is_initialized), TAG, "read failed");
    if (!is_initialized || (new_count != counter->count)) {
        ESP_LOGE(TAG, "write did not read back");
        return ESP_FAIL;
    }
    return ESP_OK;
}
