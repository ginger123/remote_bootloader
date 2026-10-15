#include "ota_link.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "ota_link";

// From the end of our TX to the start of the backend's reply: the backend board's RX poll, the
// serial hops to the host and back, and the host's own handling.
#define OTA_LINK_TURNAROUND_MS 1500

// Size of a packet the backend sends, 0 for any other type.
static size_t rx_packet_size(uint8_t type)
{
    switch (type) {
    case OTA_PROTO_TYPE_VERSION_RESP:
        return sizeof(ota_proto_version_resp_t);
    case OTA_PROTO_TYPE_DATA:
        return sizeof(ota_proto_data_t);
    case OTA_PROTO_TYPE_SECTOR_HASH_RESP:
        return sizeof(ota_proto_sector_hash_resp_t);
    case OTA_PROTO_TYPE_UPDATE_COMPLETE_ACK:
        return sizeof(ota_proto_update_complete_t);
    case OTA_PROTO_TYPE_ABORT:
        return sizeof(ota_proto_abort_t);
    default:
        return 0;
    }
}

OtaLink::OtaLink(LoraLink &link, uint16_t device_id)
    : link_(link), device_id_(device_id)
{
}

uint32_t OtaLink::reply_timeout_ms(ota_proto_type_t type, uint32_t packets) const
{
    return packets * link_.time_on_air_ms(rx_packet_size(type)) + OTA_LINK_TURNAROUND_MS;
}

void OtaLink::fill_hdr(ota_proto_type_t type)
{
    tx_.hdr.proto_version = OTA_PROTO_VERSION;
    tx_.hdr.type = type;
    tx_.hdr.device_id = device_id_;
}

esp_err_t OtaLink::send_version_req(uint32_t current_ver)
{
    fill_hdr(OTA_PROTO_TYPE_VERSION_REQ);
    tx_.version_req.current_ver = current_ver;
    return link_.send(tx_.raw, sizeof(tx_.version_req));
}

esp_err_t OtaLink::send_data_single_list_req(uint32_t ver, const uint32_t *block_nums, size_t count)
{
    if ((nullptr == block_nums) || (0 == count) || (count > OTA_PROTO_SINGLE_LIST_MAX_ENTRIES)) {
        return ESP_ERR_INVALID_ARG;
    }
    fill_hdr(OTA_PROTO_TYPE_DATA_SINGLE_LIST_REQ);
    tx_.data_single_list_req.req.ver = ver;
    for (size_t i = 0; i < count; i++) {
        tx_.data_single_list_req.block_num[i] = block_nums[i];
    }
    // TODO: define a block_num_t/sector_num_t type in case we want to change this in the future
    return link_.send(tx_.raw, sizeof(ota_proto_data_req_t) + count * sizeof(uint32_t));
}

esp_err_t OtaLink::send_data_range_list_req(uint32_t ver, const ota_proto_block_range_t *ranges, size_t count)
{
    if ((nullptr == ranges) || (0 == count) || (count > OTA_PROTO_RANGE_LIST_MAX_ENTRIES)) {
        return ESP_ERR_INVALID_ARG;
    }
    fill_hdr(OTA_PROTO_TYPE_DATA_RANGE_LIST_REQ);
    tx_.data_range_list_req.req.ver = ver;
    for (size_t i = 0; i < count; i++) {
        tx_.data_range_list_req.range[i] = ranges[i];
    }
    return link_.send(tx_.raw, sizeof(ota_proto_data_req_t) + count * sizeof(ota_proto_block_range_t));
}

esp_err_t OtaLink::send_sector_hash_req(uint32_t ver, uint16_t sector_start, uint16_t sector_end)
{
    fill_hdr(OTA_PROTO_TYPE_SECTOR_HASH_REQ);
    tx_.sector_hash_req.ver = ver;
    tx_.sector_hash_req.sector_start = sector_start;
    tx_.sector_hash_req.sector_end = sector_end;
    return link_.send(tx_.raw, sizeof(tx_.sector_hash_req));
}

esp_err_t OtaLink::send_update_complete(uint32_t ver, ota_proto_status_t status)
{
    fill_hdr(OTA_PROTO_TYPE_UPDATE_COMPLETE);
    tx_.update_complete.ver = ver;
    tx_.update_complete.status = status;
    return link_.send(tx_.raw, sizeof(tx_.update_complete));
}

esp_err_t OtaLink::receive(ota_proto_packet_t *pkt, uint32_t accept_mask, uint32_t timeout_ms)
{
    if (nullptr == pkt) {
        return ESP_ERR_INVALID_ARG;
    }
    // The backend may abort at any time, not only in answer to a request.
    accept_mask |= OTA_LINK_TYPE_BIT(OTA_PROTO_TYPE_ABORT);

    const TickType_t start = xTaskGetTickCount();
    const TickType_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);
    
    // TODO: consider whether we really need this loop here or should it exist on 
    // this functions caller
    while (true) {
        // Unsigned subtraction, so a wrap of the tick count is harmless.
        TickType_t elapsed = xTaskGetTickCount() - start;
        TickType_t remaining = (elapsed < timeout_ticks) ? (timeout_ticks - elapsed) : 0;

        size_t len = 0;
        esp_err_t err = link_.receive(pkt->raw, sizeof(pkt->raw), &len, pdTICKS_TO_MS(remaining));
        if ((ESP_FAIL == err) || (ESP_ERR_INVALID_SIZE == err)) {
            // One bad packet (CRC, too long); the next one may be fine.
            ESP_LOGW(TAG, "RX error: %s", esp_err_to_name(err));
            continue;
        }
        if (ESP_OK != err) {
            return err;
        }

        if ((len < sizeof(ota_proto_hdr_t)) || (OTA_PROTO_VERSION != pkt->hdr.proto_version)) {
            ESP_LOGW(TAG, "dropped %u bytes: not an OTA packet", (unsigned)len);
            continue;
        }
        const uint8_t type = pkt->hdr.type;
        // TODO: consider adding a broadcast address/broadcast subspace.
        if (device_id_ != pkt->hdr.device_id) {
            ESP_LOGW(TAG, "dropped type 0x%02x: for device %u", type, (unsigned)pkt->hdr.device_id);
            continue;
        }
        const size_t expected_len = rx_packet_size(type);
        if (0 == expected_len) {
            ESP_LOGW(TAG, "dropped type 0x%02x: not a backend packet", type);
            continue;
        }
        if (expected_len != len) {
            ESP_LOGW(TAG, "dropped type 0x%02x: %u bytes, expected %u", type, (unsigned)len, (unsigned)expected_len);
            continue;
        }
        if (0 == (accept_mask & OTA_LINK_TYPE_BIT(type))) {
            ESP_LOGW(TAG, "dropped type 0x%02x: not expected now", type);
            continue;
        }
        ESP_LOGI(TAG, "RX type 0x%02x rssi=%.1f dBm snr=%.1f dB", type, link_.last_rssi(), link_.last_snr());
        return ESP_OK;
    }
}
