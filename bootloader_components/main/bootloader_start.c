// Custom second-stage bootloader for remote_bootloader.
// Based on ESP-IDF v5.5.3 components/bootloader/subproject/main/bootloader_start.c
// (overrides the stock bootloader "main" component via bootloader_components/).
/*
 * SPDX-FileCopyrightText: 2015-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdbool.h>
#include <inttypes.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_rom_caps.h"
#include "bootloader_init.h"
#include "bootloader_utility.h"
#include "bootloader_common.h"
#include "bootloader_hooks.h"
#include "nv_state.h"
#include "boot_counter.h"

static const char *TAG = "boot";

// Value == OTA slot index (subtype ota_N -> bs->ota[N]), see partitions.csv.
typedef enum {
    BOOT_TARGET_MAIN_APP = 0,
    BOOT_TARGET_OTA_PART = 1,
} boot_target_t;

#define SHA256_HEX_LEN (NV_STATE_SHA256_LEN * 2)

// Every Nth counted boot goes to ota_part to check for an update.
#define BOOT_PERIODIC_CHECK_INTERVAL 5

static void log_sha256(const char *name, const uint8_t sha256[NV_STATE_SHA256_LEN])
{
    char hex[SHA256_HEX_LEN + 1] = {0}; // bootloader_sha256_hex_to_str() does not terminate the string
    esp_err_t err = bootloader_sha256_hex_to_str(hex, sha256, NV_STATE_SHA256_LEN);
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "%s sha256: not printable (0x%x)", name, err);
        return;
    }
    ESP_LOGW(TAG, "%s sha256: %s", name, hex);
}

// Whether the main_app slot holds the image ota_part recorded: total_sectors of it hash to the
// stored SHA256. A slot ota_part never wrote has an all-zero SHA256 on record and fails here too.
static bool main_app_is_valid(const bootloader_state_t *bs, const nv_state_t *state)
{
    const esp_partition_pos_t *part = &bs->ota[BOOT_TARGET_MAIN_APP];
    const uint32_t total_sectors = nv_state_get_total_sectors(state);
    if (total_sectors > part->size / NV_STATE_SECTOR_SIZE) {
        ESP_LOGE(TAG, "main_app: image larger than the slot");
        return false;
    }

    uint8_t calculated_hash[NV_STATE_SHA256_LEN];
    esp_err_t err = bootloader_sha256_flash_contents(part->offset, total_sectors * NV_STATE_SECTOR_SIZE, calculated_hash);
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "main_app: sha256 hashing failed (0x%x)", err);
        return false;
    }
    const uint8_t *stored_hash = nv_state_get_sha256(state);
    if (0 != memcmp(calculated_hash, stored_hash, sizeof(calculated_hash))) {
        ESP_LOGW(TAG, "main_app: sha256 mismatch");
        log_sha256("nv_state", stored_hash);
        log_sha256("flash   ", calculated_hash);
        return false;
    }
    ESP_LOGI(TAG, "main_app: sha256 ok");
    return true;
}

// Counts this boot in the log_append partition; true when it is time for ota_part to check for
// an update. A boot_counter failure also returns true: ota_part is the safe target.
static bool is_periodic_check_due(void)
{
    boot_counter_t *counter;
    esp_err_t err = boot_counter_init(&counter);
    if (ESP_OK != err) {
        ESP_LOGW(TAG, "boot counter failed init (0x%x)", err);
        // NOTE! Failiure goes to ota_part. Persistent failure persistently goes to ota_part
        return true;
    }
    err = boot_counter_increment(counter);
    if (ESP_OK != err) {
        ESP_LOGW(TAG, "boot counter failed increment (0x%x)", err);
        // NOTE! Failiure goes to ota_part. Persistent failure persistently goes to ota_part
        return true;
    }
    const uint32_t count = boot_counter_get_count(counter);
    ESP_LOGI(TAG, "boot count: %" PRIu32, count);
    return 0 == (count % BOOT_PERIODIC_CHECK_INTERVAL);
}

// main_app only when it is the verified image of a finished update and no periodic update check
// is due, ota_part otherwise. More conditions (battery level) are to be added here.
static boot_target_t get_boot_target(const bootloader_state_t *bs)
{
    const nv_state_t *state;
    esp_err_t err = nv_state_load(&state);
    if (ESP_OK != err) {
        ESP_LOGW(TAG, "nv_state invalid (0x%x)", err);
        return BOOT_TARGET_OTA_PART;
    }
    const uint8_t *sha = nv_state_get_sha256(state);
    ESP_LOGI(TAG, "nv_state: in_update=%d ver=%" PRIu32 " sector=%" PRIu32 "/%" PRIu32 " sha256=%02x%02x%02x%02x...",
             nv_state_is_in_update(state), nv_state_get_ver_number(state),
             nv_state_get_sector_num(state), nv_state_get_total_sectors(state),
             sha[0], sha[1], sha[2], sha[3]);

    if (nv_state_is_in_update(state)) {
        ESP_LOGI(TAG, "main_app: in update");
        return BOOT_TARGET_OTA_PART;
    }
    if (!main_app_is_valid(bs, state))  {
        return BOOT_TARGET_OTA_PART;
    }
    // Cold boots only: a wake from deep sleep does not get here, so it costs no flash write.
    if (is_periodic_check_due()) {
        ESP_LOGI(TAG, "main_app: periodic update check");
        return BOOT_TARGET_OTA_PART;
    }
    return BOOT_TARGET_MAIN_APP;
}

static int select_partition_number(bootloader_state_t *bs);
static int selected_boot_partition(const bootloader_state_t *bs);

/*
 * We arrive here after the ROM bootloader finished loading this second stage bootloader from flash.
 * The hardware is mostly uninitialized, flash cache is down and the app CPU is in reset.
 * We do have a stack, so we can do the initialization in C.
 */
void __attribute__((noreturn)) call_start_cpu0(void)
{
    // (0. Call the before-init hook, if available)
    if (bootloader_before_init) {
        bootloader_before_init();
    }

    // 1. Hardware initialization
    if (bootloader_init() != ESP_OK) {
        bootloader_reset();
    }

    ESP_LOGI(TAG, "Custom remote_bootloader running");

    // (1.1 Call the after-init hook, if available)
    if (bootloader_after_init) {
        bootloader_after_init();
    }

#ifdef CONFIG_BOOTLOADER_SKIP_VALIDATE_IN_DEEP_SLEEP
    // If this boot is a wake up from the deep sleep then go to the short way,
    // try to load the application which worked before deep sleep.
    // It skips a lot of checks due to it was done before (while first boot).
    bootloader_utility_load_boot_image_from_deep_sleep();
    // If it is not successful try to load an application as usual.
#endif

    // 2. Select the number of boot partition
    bootloader_state_t bs = {0};
    int boot_index = select_partition_number(&bs);
    if (boot_index == INVALID_INDEX) {
        bootloader_reset();
    }

    // 2.1 Load the TEE image
#if CONFIG_SECURE_ENABLE_TEE
    bootloader_utility_load_tee_image(&bs);
#endif

    // 3. Load the app image for booting
    bootloader_utility_load_boot_image(&bs, boot_index);
}

// Select the number of boot partition
static int select_partition_number(bootloader_state_t *bs)
{
    // 1. Load partition table
    if (!bootloader_utility_load_partition_table(bs)) {
        ESP_LOGE(TAG, "load partition table error!");
        return INVALID_INDEX;
    }

    // 2. Select the number of boot partition
    return selected_boot_partition(bs);
}

/*
 * Selects a boot partition.
 * The conditions for switching to another firmware are checked.
 */
static int selected_boot_partition(const bootloader_state_t *bs)
{
    int boot_index = bootloader_utility_get_selected_boot_partition(bs);
    if (boot_index == INVALID_INDEX) {
        return boot_index; // Unrecoverable failure (not due to corrupt ota data or bad partition contents)
    }
    if (esp_rom_get_reset_reason(0) != RESET_REASON_CORE_DEEP_SLEEP) {
        // Factory firmware.
#ifdef CONFIG_BOOTLOADER_FACTORY_RESET
        bool reset_level = false;
#if CONFIG_BOOTLOADER_FACTORY_RESET_PIN_HIGH
        reset_level = true;
#endif
        if (bootloader_common_check_long_hold_gpio_level(CONFIG_BOOTLOADER_NUM_PIN_FACTORY_RESET, CONFIG_BOOTLOADER_HOLD_TIME_GPIO, reset_level) == GPIO_LONG_HOLD) {
            ESP_LOGI(TAG, "Detect a condition of the factory reset");
            bool ota_data_erase = false;
#ifdef CONFIG_BOOTLOADER_OTA_DATA_ERASE
            ota_data_erase = true;
#endif
            const char *list_erase = CONFIG_BOOTLOADER_DATA_FACTORY_RESET;
            ESP_LOGI(TAG, "Data partitions to erase: %s", list_erase);
            if (bootloader_common_erase_part_type_data(list_erase, ota_data_erase) == false) {
                ESP_LOGE(TAG, "Not all partitions were erased");
            }
#ifdef CONFIG_BOOTLOADER_RESERVE_RTC_MEM
            bootloader_common_set_rtc_retain_mem_factory_reset_state();
#endif
            return bootloader_utility_get_selected_boot_partition(bs);
        }
#endif // CONFIG_BOOTLOADER_FACTORY_RESET
        // TEST firmware.
#ifdef CONFIG_BOOTLOADER_APP_TEST
        bool app_test_level = false;
#if CONFIG_BOOTLOADER_APP_TEST_PIN_HIGH
        app_test_level = true;
#endif
        if (bootloader_common_check_long_hold_gpio_level(CONFIG_BOOTLOADER_NUM_PIN_APP_TEST, CONFIG_BOOTLOADER_HOLD_TIME_GPIO, app_test_level) == GPIO_LONG_HOLD) {
            ESP_LOGI(TAG, "Detect a boot condition of the test firmware");
            if (bs->test.offset != 0) {
                boot_index = TEST_APP_INDEX;
                return boot_index;
            } else {
                ESP_LOGE(TAG, "Test firmware is not found in partition table");
                return INVALID_INDEX;
            }
        }
#endif // CONFIG_BOOTLOADER_APP_TEST
        // Custom boot partition selection.
        // If the selected image fails to load, bootloader_utility_load_boot_image() falls back to the other slot.
        boot_target_t target = get_boot_target(bs);
        ESP_LOGI(TAG, "Boot target: %s", BOOT_TARGET_OTA_PART == target ? "ota_part" : "main_app");
        boot_index = target;
    } else {
        // A wake from deep sleep goes straight back to main_app, without the SHA256 check (it would
        // cost time and battery on every wake). This is safe only because main_app is the one app
        // that sleeps, and it was verified on the boot that started it.
        // ota_part must therefore NEVER enter deep sleep: its wake would land here and start a
        // main_app that may be missing, half written or damaged.
        // otadata is not used: the stock code writes it once, on the first boot, and it would
        // point at ota_part ever after.
        ESP_LOGI(TAG, "Boot target: main_app (deep sleep wake)");
        boot_index = BOOT_TARGET_MAIN_APP;
    }
    return boot_index;
}

#if CONFIG_LIBC_NEWLIB
// Return global reent struct if any newlib functions are linked to bootloader
struct _reent *__getreent(void)
{
    return _GLOBAL_REENT;
}
#endif
