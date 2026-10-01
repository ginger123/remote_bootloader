#include <math.h>
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "lora_link.hpp"
#include "serial_tlv.hpp"

static const char *TAG = "backend";

// Serial <-> LoRa bridge: the host (server/lora_backend) decides what to send and what to do
// with received packets; this board only moves them between the UART and the radio.

// How long each loop iteration waits on the radio before it looks at the UART again.
#define BRIDGE_LORA_RX_WAIT_MS 20
#define BRIDGE_X10             10.0f // RSSI/SNR are sent in tenths

static void forward_lora_rx(LoraLink &link, SerialTlv &serial)
{
    static uint8_t msg[sizeof(serial_tlv_lora_rx_hdr_t) + LORA_LINK_MAX_PAYLOAD];
    size_t len = 0;
    esp_err_t err = link.receive(msg + sizeof(serial_tlv_lora_rx_hdr_t), LORA_LINK_MAX_PAYLOAD, &len,
                                 BRIDGE_LORA_RX_WAIT_MS);
    if (ESP_ERR_TIMEOUT == err) {
        return;
    }
    if (ESP_OK != err) {
        ESP_LOGW(TAG, "LoRa RX error: %s", esp_err_to_name(err));
        return;
    }

    const serial_tlv_lora_rx_hdr_t hdr = {
        .rssi_x10 = (int16_t)lroundf(link.last_rssi() * BRIDGE_X10),
        .snr_x10 = (int16_t)lroundf(link.last_snr() * BRIDGE_X10),
    };
    memcpy(msg, &hdr, sizeof(hdr));
    err = serial.send(SERIAL_TLV_TYPE_LORA_RX, msg, sizeof(hdr) + len);
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "forwarding LoRa RX failed: %s", esp_err_to_name(err));
    }
}

static void handle_host_frame(LoraLink &link, SerialTlv &serial, const serial_tlv_frame_t &frame)
{
    switch (frame.type) {
    case SERIAL_TLV_TYPE_LORA_TX: {
        const serial_tlv_lora_tx_result_t result = {.err = link.send(frame.value, frame.len)};
        if (ESP_OK != result.err) {
            ESP_LOGE(TAG, "LoRa TX of %u bytes failed: %s", (unsigned)frame.len, esp_err_to_name(result.err));
        }
        esp_err_t err = serial.send(SERIAL_TLV_TYPE_LORA_TX_RESULT, &result, sizeof(result));
        if (ESP_OK != err) {
            ESP_LOGE(TAG, "sending TX result failed: %s", esp_err_to_name(err));
        }
        break;
    }
    default:
        // Probably a newer host; skip so both sides can be upgraded separately.
        ESP_LOGW(TAG, "unknown frame type 0x%02x (%u bytes) ignored", frame.type, (unsigned)frame.len);
        break;
    }
}

// One task serves both directions because LoraLink is not thread-safe.
static void bridge_loop(LoraLink &link, SerialTlv &serial)
{
    serial_tlv_frame_t frame;

    while (true) {
        forward_lora_rx(link, serial);
        while (serial.poll(&frame)) {
            handle_host_frame(link, serial, frame);
        }
    }
}

extern "C" void app_main(void)
{
    static SerialTlv serial;
    esp_err_t err = serial.init();
    if (ESP_OK == err) {
        err = serial.redirect_logs();
    }
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "serial init failed: %s", esp_err_to_name(err));
        return;
    }

    static LoraLink link;
    err = link.init();
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "LoRa init failed: %s", esp_err_to_name(err));
        return;
    }

    const serial_tlv_ready_t ready = {.protocol_version = SERIAL_TLV_PROTOCOL_VERSION};
    err = serial.send(SERIAL_TLV_TYPE_READY, &ready, sizeof(ready));
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "sending READY failed: %s", esp_err_to_name(err));
    }
    bridge_loop(link, serial);
}
