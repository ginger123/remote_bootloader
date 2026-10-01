#include "serial_tlv.hpp"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "sdkconfig.h"

static const char *TAG = "serial_tlv";

#define SERIAL_TLV_UART        ((uart_port_t)CONFIG_ESP_CONSOLE_UART_NUM)
#define SERIAL_TLV_UART_RX_BUF 1024
// A log line that can't get the buffer in this time is dropped rather than blocking its task
// forever (e.g. a log emitted while already inside the log hook).
#define SERIAL_TLV_LOG_LOCK_MS 100

// Too big for a task stack, so it is shared and guarded by s_log_mutex.
static char s_log_buf[SERIAL_TLV_LOG_BUF_SIZE];
static StaticSemaphore_t s_log_mutex_buf;
static SemaphoreHandle_t s_log_mutex = nullptr;
static SerialTlv *s_log_sink = nullptr;

static int log_vprintf(const char *fmt, va_list args)
{
    if (pdTRUE != xSemaphoreTake(s_log_mutex, pdMS_TO_TICKS(SERIAL_TLV_LOG_LOCK_MS))) {
        return 0;
    }
    int len = vsnprintf(s_log_buf, sizeof(s_log_buf), fmt, args);
    if (len >= (int)sizeof(s_log_buf)) {
        len = sizeof(s_log_buf) - 1; // truncated
    }
    if (len > 0) {
        // A failure can't be logged from inside the log hook; the line is lost.
        (void)s_log_sink->send(SERIAL_TLV_TYPE_LOG, s_log_buf, len);
    }
    xSemaphoreGive(s_log_mutex);
    return len;
}

esp_err_t SerialTlv::init()
{
    if (initialized_) {
        return ESP_OK;
    }
    tx_mutex_ = xSemaphoreCreateMutexStatic(&tx_mutex_buf_);
    // The console already configured baud rate and pins; the driver adds buffered, blocking I/O.
    ESP_RETURN_ON_ERROR(uart_driver_install(SERIAL_TLV_UART, SERIAL_TLV_UART_RX_BUF, 0, 0, NULL, 0),
                        TAG, "uart_driver_install failed");
    initialized_ = true;
    return ESP_OK;
}

esp_err_t SerialTlv::send(serial_tlv_type_t type, const void *value, size_t len)
{
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if ((len > UINT16_MAX) || ((nullptr == value) && (0 != len))) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t head[SERIAL_TLV_SOF_SIZE + sizeof(serial_tlv_hdr_t)] = {SERIAL_TLV_SOF0, SERIAL_TLV_SOF1};
    const serial_tlv_hdr_t hdr = {.type = (uint8_t)type, .len = (uint16_t)len};
    memcpy(head + SERIAL_TLV_SOF_SIZE, &hdr, sizeof(hdr));

    uint32_t crc = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(&hdr), sizeof(hdr));
    if (0 != len) {
        crc = esp_rom_crc32_le(crc, static_cast<const uint8_t *>(value), len);
    }

    // Frames from different tasks must not interleave.
    xSemaphoreTake(tx_mutex_, portMAX_DELAY);
    bool ok = (uart_write_bytes(SERIAL_TLV_UART, head, sizeof(head)) >= 0);
    if (ok && (0 != len)) {
        ok = (uart_write_bytes(SERIAL_TLV_UART, value, len) >= 0);
    }
    if (ok) {
        ok = (uart_write_bytes(SERIAL_TLV_UART, &crc, sizeof(crc)) >= 0);
    }
    xSemaphoreGive(tx_mutex_);
    return ok ? ESP_OK : ESP_FAIL;
}

void SerialTlv::rx_reset()
{
    rx_state_ = RxState::SOF0;
    rx_count_ = 0;
}

bool SerialTlv::rx_byte(uint8_t byte, serial_tlv_frame_t *out)
{
    switch (rx_state_) {
    case RxState::SOF0:
        if (SERIAL_TLV_SOF0 == byte) {
            rx_state_ = RxState::SOF1;
        }
        break;
    case RxState::SOF1:
        if (SERIAL_TLV_SOF1 == byte) {
            rx_state_ = RxState::HDR;
            rx_count_ = 0;
        } else if (SERIAL_TLV_SOF0 != byte) {
            rx_reset();
        }
        break;
    case RxState::HDR:
        reinterpret_cast<uint8_t *>(&rx_hdr_)[rx_count_++] = byte;
        if (sizeof(rx_hdr_) == rx_count_) {
            rx_count_ = 0;
            if (rx_hdr_.len > SERIAL_TLV_RX_MAX_VALUE) {
                // ESP_LOGW(TAG, "dropping frame type 0x%02x: len %u too long", rx_hdr_.type, (unsigned)rx_hdr_.len);
                rx_reset();
            } else {
                rx_state_ = (0 == rx_hdr_.len) ? RxState::CRC : RxState::VALUE;
            }
        }
        break;
    case RxState::VALUE:
        rx_value_[rx_count_++] = byte;
        if (rx_hdr_.len == rx_count_) {
            rx_state_ = RxState::CRC;
            rx_count_ = 0;
        }
        break;
    case RxState::CRC:
        rx_crc_[rx_count_++] = byte;
        if (sizeof(rx_crc_) == rx_count_) {
            uint32_t expected = 0;
            memcpy(&expected, rx_crc_, sizeof(expected));
            uint32_t crc = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(&rx_hdr_), sizeof(rx_hdr_));
            crc = esp_rom_crc32_le(crc, rx_value_, rx_hdr_.len);
            rx_reset();
            if (expected == crc) {
                out->type = rx_hdr_.type;
                out->len = rx_hdr_.len;
                out->value = rx_value_;
                return true;
            }
            // ESP_LOGW(TAG, "dropping frame type 0x%02x: bad CRC", rx_hdr_.type);
        }
        break;
    }
    return false;
}

bool SerialTlv::poll(serial_tlv_frame_t *out)
{
    if (!initialized_ || (nullptr == out)) {
        return false;
    }
    uint8_t byte = 0;
    while (1 == uart_read_bytes(SERIAL_TLV_UART, &byte, 1, 0)) {
        if (rx_byte(byte, out)) {
            return true;
        }
    }
    return false;
}

esp_err_t SerialTlv::redirect_logs()
{
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (nullptr == s_log_mutex) {
        s_log_mutex = xSemaphoreCreateMutexStatic(&s_log_mutex_buf);
    }
    s_log_sink = this;
    esp_log_set_vprintf(log_vprintf);
    return ESP_OK;
}
