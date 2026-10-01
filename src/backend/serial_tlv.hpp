#pragma once

#include <stddef.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_err.h"
#include "serial_tlv_proto.h"

/** One frame received from the host. value points into SerialTlv and is valid until the next poll(). */
typedef struct {
    uint8_t type;
    uint16_t len;
    const uint8_t *value;
} serial_tlv_frame_t;

/**
 * TLV framing over the console UART (the board's only USB serial port), see serial_tlv_proto.h.
 *
 * send() may be called from any task; poll() from one task only. Only one instance may
 * redirect logs.
 */
class SerialTlv {
public:
    SerialTlv() = default;

    SerialTlv(const SerialTlv &) = delete;
    SerialTlv &operator=(const SerialTlv &) = delete;

    /** Install the UART driver on the console UART. */
    esp_err_t init();

    /** Send one frame. value may be NULL when len is 0. */
    esp_err_t send(serial_tlv_type_t type, const void *value, size_t len);

    /**
     * Consume the bytes received so far, without blocking.
     *
     * @return true if a complete, CRC-checked frame was written to out. Call again until it
     *         returns false to drain the UART.
     */
    bool poll(serial_tlv_frame_t *out);

    /** Send ESP_LOGx output as LOG frames from now on, instead of as plain text. */
    esp_err_t redirect_logs();

private:
    enum class RxState : uint8_t { SOF0, SOF1, HDR, VALUE, CRC };

    void rx_reset();
    bool rx_byte(uint8_t byte, serial_tlv_frame_t *out);

    bool initialized_ = false;
    StaticSemaphore_t tx_mutex_buf_;
    SemaphoreHandle_t tx_mutex_ = nullptr;

    RxState rx_state_ = RxState::SOF0;
    size_t rx_count_ = 0; // bytes collected in the current state
    serial_tlv_hdr_t rx_hdr_ = {};
    uint8_t rx_value_[SERIAL_TLV_RX_MAX_VALUE];
    uint8_t rx_crc_[SERIAL_TLV_CRC_SIZE];
};
