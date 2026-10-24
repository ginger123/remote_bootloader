#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_partition.h"
#include "nv_state.hpp"
#include "ota_link.hpp"

// Sectors that are downloaded into RAM, verified and then flashed together. A larger group means
// fewer hash requests and NVS commits, and a larger buffer inside OtaUpdate.
#define OTA_UPDATE_SECTORS_PER_GROUP 4
#define OTA_UPDATE_BLOCKS_PER_GROUP  (OTA_UPDATE_SECTORS_PER_GROUP * OTA_PROTO_BLOCKS_PER_SECTOR)
#define OTA_UPDATE_BITS_PER_BYTE     8

/**
 * The update process of the front unit: asks the backend for a new version, downloads the image
 * group by group and writes it to the main_app partition, keeping its progress in NvState so an
 * interrupted update resumes after a reboot.
 *
 * A group is flashed only after its CRC matched the backend's, so missing or damaged data never
 * costs an erase cycle.
 *
 * The object holds the group buffer, so it must not live on a stack.
 */
class OtaUpdate {
public:
    /**
     * Download progress: done_blocks of total_blocks are received. Called from run(), on its task,
     * for every new block, so it must return quickly. done_blocks may go back when damaged sectors
     * are downloaded again.
     */
    using ProgressCallback = void (*)(void *ctx, uint32_t done_blocks, uint32_t total_blocks);

    /** ota and nv_state must be initialized by the caller and outlive this object. */
    OtaUpdate(OtaLink &ota, NvState &nv_state);

    OtaUpdate(const OtaUpdate &) = delete;
    OtaUpdate &operator=(const OtaUpdate &) = delete;

    /** Find the partition the image is written to. */
    esp_err_t init();

    /** Report the download progress to cb, with ctx passed through; nullptr for none. */
    void set_progress_callback(ProgressCallback cb, void *ctx);

    /**
     * Run the process until the device is up to date, the update is complete, or an error that
     * retrying can't fix (NVS, flash). Link failures, backend aborts and an image that fails its
     * SHA256 check are retried from the version request for as long as it takes. An installed
     * image that no longer matches its SHA256 is downloaded again. If the backend does not answer
     * the version request and main_app is bootable, it returns ESP_OK with *updated set, so the
     * installed main_app runs.
     *
     * @param[out] updated true if an image was written and verified, so main_app is new.
     * @return ESP_OK if the device holds the backend's version now.
     */
    esp_err_t run(bool *updated);

    /**
     * Check, without changing anything, whether main_app holds a finished update that matches its
     * stored SHA256. Needs init().
     *
     * @param[out] bootable false for an update in progress, no installed image, or a damaged one.
     */
    esp_err_t is_installed_image_bootable(bool *bootable);

private:
    // What to do with the version the backend offers.
    enum class Decision {
        UP_TO_DATE,       // the offered image is installed
        RESUME,           // the offered image is the one being downloaded
        NEW_UPDATE,       // download the offered image from its start
        REFUSE_DOWNGRADE, // the offered version is older than the stored one
    };

    esp_err_t attempt(bool *retry, bool *updated);
    Decision decide(const ota_proto_version_resp_t &offer) const;
    esp_err_t start_update(const ota_proto_version_resp_t &offer, bool *retry);
    esp_err_t check_installed_image();
    bool has_finished_image_in_nvstate() const;
    esp_err_t restart_download();
    esp_err_t receive(uint32_t accept_mask, uint32_t timeout_ms);
    esp_err_t get_version(ota_proto_version_resp_t *resp);
    esp_err_t save_metadata(const ota_proto_version_resp_t &version);

    esp_err_t download_group(uint32_t ver, uint16_t first_sector, uint16_t num_sectors, uint32_t *crc);
    esp_err_t request_missing(uint32_t ver, uint32_t first_block, uint32_t num_blocks);
    esp_err_t receive_burst(uint32_t ver, uint32_t first_block, uint32_t num_blocks, uint32_t *missing);
    esp_err_t fetch_crc(uint32_t ver, uint16_t sector_start, uint16_t sector_end, uint32_t *crc);
    esp_err_t mark_bad_sectors(uint32_t ver, uint16_t first_sector, uint16_t num_sectors, uint32_t *missing);

    esp_err_t flash_group(uint16_t first_sector, uint16_t num_sectors, uint32_t crc);
    esp_err_t check_image_hash(uint32_t total_sectors, bool *matches);
    void send_complete(uint32_t ver, ota_proto_status_t status);
    void report_progress(uint32_t done_blocks) const;

    bool is_received(uint32_t block) const;
    void set_received(uint32_t block);

    OtaLink &ota_;
    NvState &nv_state_;
    const esp_partition_t *partition_ = nullptr;
    ProgressCallback progress_cb_ = nullptr;
    void *progress_ctx_ = nullptr;

    ota_proto_packet_t pkt_ = {};
    ota_proto_block_range_t ranges_[OTA_PROTO_RANGE_LIST_MAX_ENTRIES] = {};
    // The group being downloaded, and one bit per block of it that was received.
    uint8_t group_buf_[OTA_UPDATE_SECTORS_PER_GROUP * OTA_PROTO_SECTOR_SIZE] = {};
    uint8_t received_[OTA_UPDATE_BLOCKS_PER_GROUP / OTA_UPDATE_BITS_PER_BYTE] = {};
};
