// Read/write access to the boot counter stored in the log_append partition.
// Bootloader side: no malloc. The bootloader is the only writer; ota_part only reads.
#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "boot_counter_format.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct boot_counter boot_counter_t;

/**
 * @brief Find the log_append partition and load the boot count from it.
 *
 * A sector without BOOT_COUNTER_MAGIC is erased and initialized, its count is 0.
 * The counter lives in module-owned static storage; *out_counter always points to it,
 * even on error. On any error the count is 0 and boot_counter_increment() is refused.
 *
 * @return
 * - ESP_OK: the count was read (or the sector was initialized).
 * - ESP_ERR_INVALID_ARG: out_counter is NULL.
 * - ESP_ERR_NOT_FOUND: there is no log_append partition.
 * - ESP_ERR_INVALID_SIZE: the partition is not one sector.
 * - Other: reading, erasing or writing the flash failed.
 */
esp_err_t boot_counter_init(boot_counter_t **out_counter);

/** @brief Number of boots counted since the sector was last erased, 0..BOOT_COUNTER_CAPACITY. */
uint32_t boot_counter_get_count(const boot_counter_t *counter);

/**
 * @brief Count one boot: write BOOT_COUNTER_MARK to the next free slot.
 *
 * With no free slot left (or a slot that is neither marked nor erased) the sector is erased and
 * initialized first, so the count wraps around from BOOT_COUNTER_CAPACITY to 1.
 *
 * @return
 * - ESP_OK: the boot was counted, boot_counter_get_count() returns the new count.
 * - ESP_ERR_INVALID_STATE: counter is NULL or boot_counter_init() has not succeeded.
 * - Other: erasing or writing the flash failed, or the write did not read back.
 */
esp_err_t boot_counter_increment(boot_counter_t *counter);

#ifdef __cplusplus
}
#endif
