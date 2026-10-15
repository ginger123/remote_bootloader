#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "lora_link.hpp"
#include "ota_proto.h"

/** Bit of a packet type (ota_proto_type_t) in the accept mask of OtaLink::receive(). */
#define OTA_LINK_TYPE_BIT(type) (1u << (type))

/**
 * The front unit's side of the OTA protocol (ota_proto.h) on top of a LoraLink: builds and sends
 * the front -> back packets, and receives and checks the back -> front ones.
 *
 * It only guarantees well-formed packets. Whether the fields make sense (the version is the one
 * being downloaded, the block was asked for, ...) is up to the caller.
 */
class OtaLink {
public:
    /** link must be initialized by the caller and outlive this object. */
    OtaLink(LoraLink &link, uint16_t device_id);

    OtaLink(const OtaLink &) = delete;
    OtaLink &operator=(const OtaLink &) = delete;

    esp_err_t send_version_req(uint32_t current_ver);

    /** @return ESP_ERR_INVALID_ARG if count is 0 or above OTA_PROTO_SINGLE_LIST_MAX_ENTRIES. */
    esp_err_t send_data_single_list_req(uint32_t ver, const uint32_t *block_nums, size_t count);

    /** @return ESP_ERR_INVALID_ARG if count is 0 or above OTA_PROTO_RANGE_LIST_MAX_ENTRIES. */
    esp_err_t send_data_range_list_req(uint32_t ver, const ota_proto_block_range_t *ranges, size_t count);

    /** Sectors [sector_start, sector_end). */
    esp_err_t send_sector_hash_req(uint32_t ver, uint16_t sector_start, uint16_t sector_end);

    esp_err_t send_update_complete(uint32_t ver, ota_proto_status_t status);

    /**
     * Wait up to timeout_ms for a packet meant for this device whose type is in accept_mask
     * (OTA_LINK_TYPE_BIT of each expected type). Read the member of pkt that matches
     * pkt->hdr.type.
     *
     * ABORT is accepted whatever the mask is, because the backend may send it at any time, so
     * the caller must always check for it. Any other packet (not ours, malformed, a type that
     * isn't expected now) is dropped and the wait goes on.
     *
     * @return ESP_ERR_TIMEOUT if no such packet arrived, or the error of LoraLink::receive() if
     *         the link can't be used.
     */
    esp_err_t receive(ota_proto_packet_t *pkt, uint32_t accept_mask, uint32_t timeout_ms);

    /**
     * Timeout for receive() that fits the modem settings: the time on air of packets packets of
     * the backend's type, plus the backend's turnaround (OTA_LINK_TURNAROUND_MS).
     */
    uint32_t reply_timeout_ms(ota_proto_type_t type, uint32_t packets) const;

private:
    void fill_hdr(ota_proto_type_t type);

    LoraLink &link_;
    uint16_t device_id_;
    // Kept here so a packet isn't built on the caller's stack.
    ota_proto_packet_t tx_ = {};
};
