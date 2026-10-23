#include "ota_update.hpp"

#include <inttypes.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "mbedtls/sha256.h"

static const char *TAG = "ota_update";

// The partition the image is written to.
#define OTA_UPDATE_PARTITION_LABEL "main_app"

// Request rounds in a row that brought no new block before the attempt is given up and started
// over from the version request.
#define OTA_UPDATE_MAX_STALLED_ROUNDS 5
// CRC mismatches of one group before the attempt is given up.
#define OTA_UPDATE_MAX_CRC_MISMATCHES 3
// How often SECTOR_HASH_REQ and UPDATE_COMPLETE are sent before their answer is given up.
#define OTA_UPDATE_REQ_RETRIES        3
// Pause before starting over after a failed attempt.
#define OTA_UPDATE_RETRY_DELAY_MS     5000

// VERSION_REQs without an answer before the backend counts as absent: about 70 s with the
// timeout and period below.
#define OTA_UPDATE_MAX_VERSION_REQS        10
#define OTA_UPDATE_VERSION_REQ_PERIOD_MS   5000
#define OTA_UPDATE_VERSION_RESP_TIMEOUT_MS 2000
// Longest silence inside a DATA burst. One DATA packet is about 45 ms on air with the modem
// settings of LoraLink, so this covers many lost packets in a row.
#define OTA_UPDATE_DATA_TIMEOUT_MS         3000
#define OTA_UPDATE_HASH_RESP_TIMEOUT_MS    3000
#define OTA_UPDATE_COMPLETE_ACK_TIMEOUT_MS 3000
#define OTA_UPDATE_DATA_LOG_PERIOD         16 // blocks between two progress logs

#define OTA_UPDATE_RECEIVED_BYTES_PER_SECTOR (OTA_PROTO_BLOCKS_PER_SECTOR / OTA_UPDATE_BITS_PER_BYTE)

static_assert(OTA_UPDATE_SECTORS_PER_GROUP >= 1, "a group holds at least one sector");
static_assert(0 == OTA_PROTO_BLOCKS_PER_SECTOR % OTA_UPDATE_BITS_PER_BYTE,
              "a sector's blocks must fill whole bytes of the received bitmap");
static_assert(NV_STATE_SHA256_LEN == OTA_PROTO_SHA256_LEN, "the SHA256 of VERSION_RESP is stored as it is");
static_assert(NV_STATE_SECTOR_SIZE == OTA_PROTO_SECTOR_SIZE, "the stored sector counts are in protocol sectors");

OtaUpdate::OtaUpdate(OtaLink &ota, NvState &nv_state)
    : ota_(ota), nv_state_(nv_state)
{
}

esp_err_t OtaUpdate::init()
{
    partition_ = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0,
                                          OTA_UPDATE_PARTITION_LABEL);
    if (nullptr == partition_) {
        ESP_LOGE(TAG, "no %s partition", OTA_UPDATE_PARTITION_LABEL);
        return ESP_ERR_NOT_FOUND;
    }
    return ESP_OK;
}

void OtaUpdate::set_progress_callback(ProgressCallback cb, void *ctx)
{
    progress_cb_ = cb;
    progress_ctx_ = ctx;
}

esp_err_t OtaUpdate::run(bool *updated)
{
    *updated = false;
    if (nullptr == partition_) {
        return ESP_ERR_INVALID_STATE;
    }
    while (true) {
        bool retry = false;
        esp_err_t err = attempt(&retry, updated);
        if (!retry) {
            return err;
        }
        ESP_LOGW(TAG, "attempt failed: %s, starting over", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(OTA_UPDATE_RETRY_DELAY_MS));
    }
}

// One pass from the version request to the end of the update. *retry tells whether a failure is
// one of the link or the backend, which another attempt may get past; it resumes at the sector
// stored in NvState. *updated is set once a downloaded image passed its SHA256 check.
esp_err_t OtaUpdate::attempt(bool *retry, bool *updated)
{
    *retry = false;
    ESP_RETURN_ON_ERROR(check_installed_image(), TAG, "image check failed");

    // check_installed_image() turned a damaged image into an update in progress, so this is false
    // for a damaged, half-written or never installed main_app.
    const bool image_bootable = !nv_state_.is_in_update() && (0 != nv_state_.get_total_sectors());

    *retry = true;
    ota_proto_version_resp_t version;
    esp_err_t err = get_version(&version);
    if ((ESP_ERR_TIMEOUT == err) && image_bootable) {
        // No backend: run the installed main_app rather than wait for one; a later ota_part run asks again.
        ESP_LOGW(TAG, "no backend, keeping ver %" PRIu32, nv_state_.get_ver_number());
        *retry = false;
        *updated = true;
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(err, TAG, "version check failed");

    Decision decision = decide(version);
    if (Decision::REFUSE_DOWNGRADE == decision) {
        ESP_LOGW(TAG, "refusing the downgrade from ver %" PRIu32 " to %" PRIu32, nv_state_.get_ver_number(),
                 (uint32_t)version.new_ver);
        send_complete(version.new_ver, OTA_PROTO_STATUS_REFUSED_DOWNGRADE);
        // The stored version stays the one to run, or to finish downloading.
        decision = nv_state_.is_in_update() ? Decision::RESUME : Decision::UP_TO_DATE;
    }
    if (Decision::UP_TO_DATE == decision) {
        ESP_LOGI(TAG, "ver %" PRIu32 " is up to date", nv_state_.get_ver_number());
        *retry = false;
        *updated = true;
        return ESP_OK;
    }
    if (Decision::NEW_UPDATE == decision) {
        ESP_RETURN_ON_ERROR(start_update(version, retry), TAG, "starting the update failed");
    }
    if (Decision::RESUME == decision) {
        ESP_LOGI(TAG, "resuming the update to ver %" PRIu32 " at sector %" PRIu32 "/%" PRIu32,
                 nv_state_.get_ver_number(), nv_state_.get_sector_num(), nv_state_.get_total_sectors());
    }

    const uint32_t ver = nv_state_.get_ver_number();
    const uint32_t total_sectors = nv_state_.get_total_sectors();
    const size_t partition_sectors = partition_->size / OTA_PROTO_SECTOR_SIZE;
    *retry = false;
    if ((0 == total_sectors) || (total_sectors > partition_sectors) || (nv_state_.get_sector_num() > total_sectors)) {
        ESP_LOGE(TAG, "stored update state is inconsistent: sector %" PRIu32 "/%" PRIu32,
                 nv_state_.get_sector_num(), total_sectors);
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t sector = nv_state_.get_sector_num();
    report_progress(sector * OTA_PROTO_BLOCKS_PER_SECTOR);
    while (sector < total_sectors) {
        uint32_t num_sectors = total_sectors - sector;
        if (num_sectors > OTA_UPDATE_SECTORS_PER_GROUP) {
            num_sectors = OTA_UPDATE_SECTORS_PER_GROUP;
        }
        uint32_t crc = 0;
        esp_err_t err = download_group(ver, (uint16_t)sector, (uint16_t)num_sectors, &crc);
        if (ESP_OK != err) {
            *retry = true;
            return err;
        }
        ESP_RETURN_ON_ERROR(flash_group((uint16_t)sector, (uint16_t)num_sectors, crc), TAG, "flashing failed");
        sector += num_sectors;
    }

    bool matches = false;
    ESP_RETURN_ON_ERROR(check_image_hash(total_sectors, &matches), TAG, "image check failed");
    if (!matches) {
        // Every group matched the backend's CRC, so the backend's own data is inconsistent or the
        // flash is failing. The unit runs unattended and has no image to boot, so the next attempt
        // downloads the image again from its start, at the cost of flash wear.
        ESP_RETURN_ON_ERROR(restart_download(), TAG, "saving the update state failed");
        send_complete(ver, OTA_PROTO_STATUS_FAILED);
        *retry = true;
        return ESP_ERR_INVALID_CRC;
    }
    ESP_RETURN_ON_ERROR(nv_state_.set_in_update(false), TAG, "saving the update state failed");
    ESP_RETURN_ON_ERROR(nv_state_.commit(), TAG, "saving the update state failed");
    ESP_LOGI(TAG, "update to ver %" PRIu32 " complete", ver);
    *updated = true;
    send_complete(ver, OTA_PROTO_STATUS_OK);
    return ESP_OK;
}

// The backend always offers one version. A newer one is taken and an older one refused. The same
// version must be the same image: if its size or SHA256 differ, the backend replaced the image
// under that version and it is downloaded anew.
OtaUpdate::Decision OtaUpdate::decide(const ota_proto_version_resp_t &offer) const
{
    const uint32_t offered_ver = offer.new_ver;
    const uint32_t stored_ver = nv_state_.get_ver_number();

    if (offered_ver > stored_ver) {
        return Decision::NEW_UPDATE;
    }
    if (offered_ver < stored_ver) {
        return Decision::REFUSE_DOWNGRADE;
    }
    if (offer.num_sectors != nv_state_.get_total_sectors()) {
        return Decision::NEW_UPDATE;
    }
    if (0 != memcmp(offer.sha256, nv_state_.get_sha256(), NV_STATE_SHA256_LEN)) {
        return Decision::NEW_UPDATE;
    }
    if (nv_state_.is_in_update()) {
        return Decision::RESUME;
    }
    return Decision::UP_TO_DATE;
}

// Stores the offered image as the update in progress, at sector 0. An image that does not fit the
// partition is the backend's mistake, which a later offer may correct, so *retry stays set for it.
esp_err_t OtaUpdate::start_update(const ota_proto_version_resp_t &offer, bool *retry)
{
    const uint32_t offered_ver = offer.new_ver;
    const uint16_t offered_sectors = offer.num_sectors;
    const size_t partition_sectors = partition_->size / OTA_PROTO_SECTOR_SIZE;

    if ((0 == offered_sectors) || (offered_sectors > partition_sectors)) {
        ESP_LOGE(TAG, "ver %" PRIu32 " with %u sectors total, %s can only hold %u", offered_ver, (unsigned)offered_sectors,
                 OTA_UPDATE_PARTITION_LABEL, (unsigned)partition_sectors);
        *retry = true;
        return ESP_ERR_INVALID_SIZE;
    }
    if (offered_ver == nv_state_.get_ver_number()) {
        ESP_LOGW(TAG, "the backend's ver %" PRIu32 " is another image than the stored one", offered_ver);
    }
    ESP_LOGI(TAG, "updating from ver %" PRIu32 " to %" PRIu32 ", %u sectors", nv_state_.get_ver_number(),
             offered_ver, (unsigned)offered_sectors);
    *retry = false;
    ESP_RETURN_ON_ERROR(save_metadata(offer), TAG, "saving the update state failed");
    return ESP_OK;
}

// The one reaction to an image in flash that does not hash to its record, whether it was just
// downloaded or was installed earlier: it becomes an update in progress at sector 0, which
// attempt() resumes with the stored version, or replaces if the backend offers a newer one.
esp_err_t OtaUpdate::restart_download()
{
    ESP_RETURN_ON_ERROR(nv_state_.set_in_update(true), TAG, "in_update");
    ESP_RETURN_ON_ERROR(nv_state_.set_sector_num(0), TAG, "sector_num");
    return nv_state_.commit();
}

// Checks the image of a finished update. The bootloader starts ota_part when that image no longer
// matches its SHA256, and the version request alone would then find the unit up to date.
esp_err_t OtaUpdate::check_installed_image()
{
    // is_installed_image_bootable() reports false both without a finished update and for a damaged
    // one. Only a damaged one is repaired here: restarting an update in progress would throw away
    // its progress, and without any image attempt() downloads one anyway.
    if (!has_finished_image_in_nvstate()) {
        return ESP_OK;
    }
    bool bootable = false;
    ESP_RETURN_ON_ERROR(is_installed_image_bootable(&bootable), TAG, "image check failed");
    if (bootable) {
        return ESP_OK;
    }
    ESP_LOGW(TAG, "installed ver %" PRIu32 " is damaged, downloading it again", nv_state_.get_ver_number());
    return restart_download();
}

esp_err_t OtaUpdate::is_installed_image_bootable(bool *bootable)
{
    *bootable = false;
    if (nullptr == partition_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!has_finished_image_in_nvstate()) {
        return ESP_OK;
    }
    return check_image_hash(nv_state_.get_total_sectors(), bootable);
}

// NvState records a finished update whose size fits the partition; whether the flash still holds
// it is check_image_hash()'s job.
bool OtaUpdate::has_finished_image_in_nvstate() const
{
    const uint32_t total_sectors = nv_state_.get_total_sectors();
    return !nv_state_.is_in_update() && (0 != total_sectors) &&
           (total_sectors <= partition_->size / OTA_PROTO_SECTOR_SIZE);
}

// OtaLink::receive() into pkt_, with the ABORT every caller has to expect turned into an error.
esp_err_t OtaUpdate::receive(uint32_t accept_mask, uint32_t timeout_ms)
{
    esp_err_t err = ota_.receive(&pkt_, accept_mask, timeout_ms);
    if (ESP_OK != err) {
        return err;
    }
    if (OTA_PROTO_TYPE_ABORT == pkt_.hdr.type) {
        ESP_LOGW(TAG, "RX ABORT ver=%" PRIu32, (uint32_t)pkt_.abort.ver);
        return ESP_ERR_NOT_FINISHED;
    }
    return ESP_OK;
}

// Asks up to OTA_UPDATE_MAX_VERSION_REQS times, then returns ESP_ERR_TIMEOUT. Without a bootable
// main_app, attempt() is retried, so the front unit still waits for a backend that boots later.
esp_err_t OtaUpdate::get_version(ota_proto_version_resp_t *resp)
{
    const uint32_t current_ver = nv_state_.get_ver_number();
    for (int i = 0; i < OTA_UPDATE_MAX_VERSION_REQS; i++) {
        esp_err_t err = ota_.send_version_req(current_ver);
        if (ESP_OK != err) {
            ESP_LOGE(TAG, "TX VERSION_REQ failed: %s", esp_err_to_name(err));
        } else {
            ESP_LOGI(TAG, "TX VERSION_REQ current_ver=%" PRIu32, current_ver);
            err = receive(OTA_LINK_TYPE_BIT(OTA_PROTO_TYPE_VERSION_RESP), OTA_UPDATE_VERSION_RESP_TIMEOUT_MS);
            if (ESP_OK == err) {
                *resp = pkt_.version_resp;
                ESP_LOGI(TAG, "RX VERSION_RESP new_ver=%" PRIu32 " num_sectors=%u sha256=%02x%02x%02x%02x...",
                         (uint32_t)resp->new_ver, (unsigned)resp->num_sectors,
                         resp->sha256[0], resp->sha256[1], resp->sha256[2], resp->sha256[3]);
                return ESP_OK;
            }
            if (ESP_ERR_TIMEOUT != err) {
                return err;
            }
            ESP_LOGW(TAG, "no VERSION_RESP (%d/%d)", i + 1, OTA_UPDATE_MAX_VERSION_REQS);
        }
        vTaskDelay(pdMS_TO_TICKS(OTA_UPDATE_VERSION_REQ_PERIOD_MS));
    }
    return ESP_ERR_TIMEOUT;
}

// NVS writes each key on its own, so a power loss may leave only the first ones written. With
// in_update first and the version last, that leaves an update in progress to the old version:
// the backend offers the new one again on the next boot and the update starts afresh. The new
// version is never stored next to the SHA256 or the size of another image.
esp_err_t OtaUpdate::save_metadata(const ota_proto_version_resp_t &version)
{
    uint8_t sha256[NV_STATE_SHA256_LEN];
    memcpy(sha256, version.sha256, sizeof(sha256));

    ESP_RETURN_ON_ERROR(nv_state_.set_in_update(true), TAG, "in_update");
    ESP_RETURN_ON_ERROR(nv_state_.set_sector_num(0), TAG, "sector_num");
    ESP_RETURN_ON_ERROR(nv_state_.set_sha256(sha256), TAG, "sha256");
    ESP_RETURN_ON_ERROR(nv_state_.set_total_sectors(version.num_sectors), TAG, "total_sectors");
    ESP_RETURN_ON_ERROR(nv_state_.set_ver_number(version.new_ver), TAG, "ver_number");
    return nv_state_.commit();
}

bool OtaUpdate::is_received(uint32_t block) const
{
    return 0 != (received_[block / OTA_UPDATE_BITS_PER_BYTE] & (1u << (block % OTA_UPDATE_BITS_PER_BYTE)));
}

void OtaUpdate::set_received(uint32_t block)
{
    received_[block / OTA_UPDATE_BITS_PER_BYTE] |= (uint8_t)(1u << (block % OTA_UPDATE_BITS_PER_BYTE));
}

// Fills group_buf_ with sectors [first_sector, first_sector + num_sectors) and returns once their
// CRC matches the backend's. Blocks that did not arrive, and the sectors of a CRC mismatch, are
// requested again.
esp_err_t OtaUpdate::download_group(uint32_t ver, uint16_t first_sector, uint16_t num_sectors, uint32_t *crc)
{
    const uint32_t first_block = (uint32_t)first_sector * OTA_PROTO_BLOCKS_PER_SECTOR;
    const uint32_t num_blocks = (uint32_t)num_sectors * OTA_PROTO_BLOCKS_PER_SECTOR;
    const uint16_t sector_end = first_sector + num_sectors;

    memset(received_, 0, sizeof(received_));
    uint32_t missing = num_blocks;
    uint32_t stalled_rounds = 0;
    uint32_t crc_mismatches = 0;

    while (true) {
        if (missing > 0) {
            const uint32_t missing_before = missing;
            ESP_RETURN_ON_ERROR(request_missing(ver, first_block, num_blocks), TAG, "TX DATA_RANGE_LIST_REQ failed");
            ESP_RETURN_ON_ERROR(receive_burst(ver, first_block, num_blocks, &missing), TAG, "DATA burst failed");
            if (missing < missing_before) {
                stalled_rounds = 0;
            } else if (++stalled_rounds >= OTA_UPDATE_MAX_STALLED_ROUNDS) {
                ESP_LOGE(TAG, "no DATA in %d requests", OTA_UPDATE_MAX_STALLED_ROUNDS);
                return ESP_ERR_TIMEOUT;
            }
            continue;
        }

        uint32_t backend_crc = 0;
        ESP_RETURN_ON_ERROR(fetch_crc(ver, first_sector, sector_end, &backend_crc), TAG, "no CRC of the sectors");
        const uint32_t local_crc = esp_rom_crc32_le(0, group_buf_, (uint32_t)num_sectors * OTA_PROTO_SECTOR_SIZE);
        const bool matches = (backend_crc == local_crc);
        ESP_LOGI(TAG, "sectors [%u, %u) crc32 local=0x%08" PRIx32 " backend=0x%08" PRIx32 ": %s",
                 (unsigned)first_sector, (unsigned)sector_end, local_crc, backend_crc, matches ? "PASS" : "FAIL");
        if (matches) {
            *crc = local_crc;
            return ESP_OK;
        }
        if (++crc_mismatches >= OTA_UPDATE_MAX_CRC_MISMATCHES) {
            return ESP_ERR_INVALID_CRC;
        }
        ESP_RETURN_ON_ERROR(mark_bad_sectors(ver, first_sector, num_sectors, &missing), TAG, "no CRC of a sector");
    }
}

// Requests the blocks of the group that are still missing, as ranges. What does not fit one
// request is left for the next round.
esp_err_t OtaUpdate::request_missing(uint32_t ver, uint32_t first_block, uint32_t num_blocks)
{
    size_t num_ranges = 0;
    uint32_t requested = 0;
    uint32_t block = 0;
    while ((block < num_blocks) && (num_ranges < OTA_PROTO_RANGE_LIST_MAX_ENTRIES)) {
        if (is_received(block)) {
            block++;
            continue;
        }
        const uint32_t range_start = block;
        while ((block < num_blocks) && !is_received(block)) {
            block++;
        }
        ranges_[num_ranges].start = first_block + range_start;
        ranges_[num_ranges].end = first_block + block;
        num_ranges++;
        requested += block - range_start;
    }
    ESP_LOGI(TAG, "TX DATA_RANGE_LIST_REQ ver=%" PRIu32 " %" PRIu32 " blocks in %u ranges from block %" PRIu32,
             ver, requested, (unsigned)num_ranges, (uint32_t)ranges_[0].start);
    return ota_.send_data_range_list_req(ver, ranges_, num_ranges);
}

// Collects DATA packets into group_buf_ until the group is complete or the radio went silent.
esp_err_t OtaUpdate::receive_burst(uint32_t ver, uint32_t first_block, uint32_t num_blocks, uint32_t *missing)
{
    while (*missing > 0) {
        esp_err_t err = receive(OTA_LINK_TYPE_BIT(OTA_PROTO_TYPE_DATA), OTA_UPDATE_DATA_TIMEOUT_MS);
        if (ESP_ERR_TIMEOUT == err) {
            ESP_LOGW(TAG, "DATA burst ended, %" PRIu32 " of %" PRIu32 " blocks missing", *missing, num_blocks);
            break;
        }
        if (ESP_OK != err) {
            return err;
        }

        const uint32_t data_ver = pkt_.data.ver;
        const uint32_t block_num = pkt_.data.block_num;
        if ((ver != data_ver) || (block_num < first_block) || (block_num - first_block >= num_blocks)) {
            ESP_LOGW(TAG, "dropped DATA ver=%" PRIu32 " block=%" PRIu32, data_ver, block_num);
            continue;
        }
        const uint32_t block = block_num - first_block;
        if (is_received(block)) {
            continue;
        }
        memcpy(group_buf_ + block * OTA_PROTO_BLOCK_SIZE, pkt_.data.data, OTA_PROTO_BLOCK_SIZE);
        set_received(block);
        (*missing)--;
        const uint32_t received = num_blocks - *missing;
        if ((0 == received % OTA_UPDATE_DATA_LOG_PERIOD) || (0 == *missing)) {
            ESP_LOGI(TAG, "RX DATA %" PRIu32 "/%" PRIu32, received, num_blocks);
        }
        report_progress(first_block + received);
    }
    return ESP_OK;
}

// The backend's CRC over sectors [sector_start, sector_end).
esp_err_t OtaUpdate::fetch_crc(uint32_t ver, uint16_t sector_start, uint16_t sector_end, uint32_t *crc)
{
    for (int i = 0; i < OTA_UPDATE_REQ_RETRIES; i++) {
        ESP_RETURN_ON_ERROR(ota_.send_sector_hash_req(ver, sector_start, sector_end), TAG, "TX SECTOR_HASH_REQ failed");
        esp_err_t err = receive(OTA_LINK_TYPE_BIT(OTA_PROTO_TYPE_SECTOR_HASH_RESP), OTA_UPDATE_HASH_RESP_TIMEOUT_MS);
        if (ESP_ERR_TIMEOUT == err) {
            ESP_LOGW(TAG, "no SECTOR_HASH_RESP for sectors [%u, %u)", (unsigned)sector_start, (unsigned)sector_end);
            continue;
        }
        if (ESP_OK != err) {
            return err;
        }

        const uint32_t resp_ver = pkt_.sector_hash_resp.ver;
        const uint16_t resp_start = pkt_.sector_hash_resp.sector_start;
        const uint16_t resp_end = pkt_.sector_hash_resp.sector_end;
        if ((ver != resp_ver) || (sector_start != resp_start) || (sector_end != resp_end)) {
            // The late answer to an earlier request.
            ESP_LOGW(TAG, "dropped SECTOR_HASH_RESP ver=%" PRIu32 " sectors [%u, %u)",
                     resp_ver, (unsigned)resp_start, (unsigned)resp_end);
            continue;
        }
        *crc = pkt_.sector_hash_resp.crc32;
        return ESP_OK;
    }
    return ESP_ERR_TIMEOUT;
}

// After a CRC mismatch of the whole group: asks for the CRC of each of its sectors and marks the
// blocks of the wrong ones as missing, so only those are downloaded again.
esp_err_t OtaUpdate::mark_bad_sectors(uint32_t ver, uint16_t first_sector, uint16_t num_sectors, uint32_t *missing)
{
    for (uint16_t i = 0; i < num_sectors; i++) {
        const uint16_t sector = first_sector + i;
        uint32_t backend_crc = 0;
        ESP_RETURN_ON_ERROR(fetch_crc(ver, sector, sector + 1, &backend_crc), TAG, "sector %u", (unsigned)sector);
        const uint32_t local_crc = esp_rom_crc32_le(0, group_buf_ + (size_t)i * OTA_PROTO_SECTOR_SIZE,
                                                    OTA_PROTO_SECTOR_SIZE);
        if (backend_crc != local_crc) {
            ESP_LOGW(TAG, "sector %u is damaged, downloading it again", (unsigned)sector);
            memset(received_ + (size_t)i * OTA_UPDATE_RECEIVED_BYTES_PER_SECTOR, 0,
                   OTA_UPDATE_RECEIVED_BYTES_PER_SECTOR);
            *missing += OTA_PROTO_BLOCKS_PER_SECTOR;
        }
    }
    if (0 == *missing) {
        // Each sector matches but the group does not, so the two answers disagree.
        ESP_LOGW(TAG, "no single sector is damaged, downloading the group again");
        memset(received_, 0, sizeof(received_));
        *missing = (uint32_t)num_sectors * OTA_PROTO_BLOCKS_PER_SECTOR;
    }
    return ESP_OK;
}

// Writes the verified group to flash and stores the progress. crc is the CRC of group_buf_.
esp_err_t OtaUpdate::flash_group(uint16_t first_sector, uint16_t num_sectors, uint32_t crc)
{
    const size_t offset = (size_t)first_sector * OTA_PROTO_SECTOR_SIZE;
    const size_t size = (size_t)num_sectors * OTA_PROTO_SECTOR_SIZE;

    ESP_RETURN_ON_ERROR(esp_partition_erase_range(partition_, offset, size), TAG, "erase failed");
    ESP_RETURN_ON_ERROR(esp_partition_write(partition_, offset, group_buf_, size), TAG, "write failed");

    const void *flash = nullptr;
    esp_partition_mmap_handle_t map = 0;
    ESP_RETURN_ON_ERROR(esp_partition_mmap(partition_, offset, size, ESP_PARTITION_MMAP_DATA, &flash, &map),
                        TAG, "mmap failed");
    const uint32_t flash_crc = esp_rom_crc32_le(0, static_cast<const uint8_t *>(flash), size);
    esp_partition_munmap(map);
    if (crc != flash_crc) {
        // Not written again: a sector that does not hold its data would only be worn further.
        ESP_LOGE(TAG, "sectors [%u, %u) read back with crc32 0x%08" PRIx32 ", wrote 0x%08" PRIx32,
                 (unsigned)first_sector, (unsigned)(first_sector + num_sectors), flash_crc, crc);
        return ESP_ERR_INVALID_CRC;
    }

    ESP_RETURN_ON_ERROR(nv_state_.set_sector_num((uint32_t)first_sector + num_sectors), TAG, "saving progress failed");
    ESP_RETURN_ON_ERROR(nv_state_.commit(), TAG, "saving progress failed");
    ESP_LOGI(TAG, "flashed sectors [%u, %u) of %" PRIu32, (unsigned)first_sector,
             (unsigned)(first_sector + num_sectors), nv_state_.get_total_sectors());
    return ESP_OK;
}

// Compares the SHA256 of the whole image in flash with the one the backend announced.
esp_err_t OtaUpdate::check_image_hash(uint32_t total_sectors, bool *matches)
{
    const size_t size = (size_t)total_sectors * OTA_PROTO_SECTOR_SIZE;
    const void *flash = nullptr;
    esp_partition_mmap_handle_t map = 0;
    ESP_RETURN_ON_ERROR(esp_partition_mmap(partition_, 0, size, ESP_PARTITION_MMAP_DATA, &flash, &map),
                        TAG, "mmap failed");
    uint8_t sha256[NV_STATE_SHA256_LEN];
    const int ret = mbedtls_sha256(static_cast<const unsigned char *>(flash), size, sha256, 0);
    esp_partition_munmap(map);
    if (0 != ret) {
        ESP_LOGE(TAG, "SHA256 failed, mbedtls code %d", ret);
        return ESP_FAIL;
    }

    *matches = (0 == memcmp(sha256, nv_state_.get_sha256(), sizeof(sha256)));
    ESP_LOGI(TAG, "image sha256 %02x%02x%02x%02x...: %s", sha256[0], sha256[1], sha256[2], sha256[3],
             *matches ? "PASS" : "FAIL");
    return ESP_OK;
}

void OtaUpdate::report_progress(uint32_t done_blocks) const
{
    if (nullptr == progress_cb_) {
        return;
    }
    progress_cb_(progress_ctx_, done_blocks, nv_state_.get_total_sectors() * OTA_PROTO_BLOCKS_PER_SECTOR);
}

// Best effort: the update's result is already stored, the backend is only told about it.
void OtaUpdate::send_complete(uint32_t ver, ota_proto_status_t status)
{
    // TODO: consider update complete ack, is it neccessary?
    for (int i = 0; i < OTA_UPDATE_REQ_RETRIES; i++) {
        esp_err_t err = ota_.send_update_complete(ver, status);
        if (ESP_OK != err) {
            ESP_LOGE(TAG, "TX UPDATE_COMPLETE failed: %s", esp_err_to_name(err));
            return;
        }
        ESP_LOGI(TAG, "TX UPDATE_COMPLETE ver=%" PRIu32 " status=%d", ver, (int)status);
        err = receive(OTA_LINK_TYPE_BIT(OTA_PROTO_TYPE_UPDATE_COMPLETE_ACK), OTA_UPDATE_COMPLETE_ACK_TIMEOUT_MS);
        if (ESP_OK == err) {
            ESP_LOGI(TAG, "RX UPDATE_COMPLETE_ACK ver=%" PRIu32 " status=%u",
                     (uint32_t)pkt_.update_complete.ver, (unsigned)pkt_.update_complete.status);
            return;
        }
        ESP_LOGW(TAG, "no UPDATE_COMPLETE_ACK: %s", esp_err_to_name(err));
    }
}
