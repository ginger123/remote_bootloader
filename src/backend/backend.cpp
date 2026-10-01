#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "lora_link.hpp"

static const char *TAG = "backend";

// LoRa pong test: answer each "PING <n>" from ota_part with "PONG <n>".
#define LORA_RX_WAIT_MS 5000
#define LORA_MSG_MAX    32
#define LORA_PING_PREFIX "PING "

// Checks both directions from this side: backend RX of the ping, then backend TX of the pong.
static void lora_pong_loop(LoraLink &link)
{
    uint8_t buf[LORA_MSG_MAX];
    uint32_t pongs = 0;

    while (true) {
        size_t len = 0;
        esp_err_t err = link.receive(buf, sizeof(buf) - 1, &len, LORA_RX_WAIT_MS);
        if (ESP_ERR_TIMEOUT == err) {
            ESP_LOGI(TAG, "waiting for PING...");
            continue;
        }
        if (ESP_OK != err) {
            ESP_LOGW(TAG, "RX error: %s", esp_err_to_name(err));
            continue;
        }
        buf[len] = '\0';
        const char *msg = reinterpret_cast<const char *>(buf);
        ESP_LOGI(TAG, "RX \"%s\" rssi=%.1f dBm snr=%.1f dB", msg, link.last_rssi(), link.last_snr());

        uint32_t seq = 0;
        if (0 != strncmp(msg, LORA_PING_PREFIX, strlen(LORA_PING_PREFIX))
            || 1 != sscanf(msg + strlen(LORA_PING_PREFIX), "%" SCNu32, &seq)) {
            ESP_LOGW(TAG, "not a PING, ignored");
            continue;
        }

        int reply_len = snprintf(reinterpret_cast<char *>(buf), sizeof(buf), "PONG %" PRIu32, seq);
        err = link.send(buf, reply_len);
        if (ESP_OK == err) {
            pongs++;
            ESP_LOGI(TAG, "TX PONG %" PRIu32 " ok (total %" PRIu32 ")", seq, pongs);
        } else {
            ESP_LOGE(TAG, "TX PONG %" PRIu32 " failed: %s", seq, esp_err_to_name(err));
        }
    }
}

extern "C" void app_main(void)
{
    static LoraLink link;
    esp_err_t err = link.init();
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "LoRa init failed: %s", esp_err_to_name(err));
        return;
    }
    lora_pong_loop(link);
}
