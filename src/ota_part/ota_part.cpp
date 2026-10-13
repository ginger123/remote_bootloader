#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nv_state.hpp"
#include "lora_link.hpp"
#include "ota_link.hpp"
#include "ota_update.hpp"

static const char *TAG = "ota_part";

// Which link test app_main() runs. Set to 1 for the raw LoRa ping test (backend side:
// lora_backend.ping_pong), 0 for the OTA process (lora_backend.ota_responder).
#define OTA_PART_LORA_PING_TEST 0

// Placeholder until the source of the device id is decided (docs/ota_protocol.md).
#define OTA_PART_DEVICE_ID 1

// LoRa ping test: send "PING <n>", expect "PONG <n>" from the backend board.
#define LORA_PING_PERIOD_MS  2000
#define LORA_PONG_TIMEOUT_MS 1000
#define LORA_MSG_MAX         32

static esp_err_t init_nv_state(NvState &nv_state)
{
	esp_err_t err = nv_state.init();
	if (err != ESP_OK) {
		printf("[OTA_PART] nv_state invalid: %s\r\n", esp_err_to_name(err));
		return err;
	}
	const uint8_t *sha = nv_state.get_sha256();
	printf("[OTA_PART] nv_state: in_update=%d ver=%" PRIu32 " sector=%" PRIu32 "/%" PRIu32 " sha256=%02x%02x%02x%02x...\r\n",
	       nv_state.is_in_update(), nv_state.get_ver_number(),
	       nv_state.get_sector_num(), nv_state.get_total_sectors(),
	       sha[0], sha[1], sha[2], sha[3]);
	return ESP_OK;
}

#if OTA_PART_LORA_PING_TEST
// Checks both directions: ota_part TX -> backend RX, then backend TX -> ota_part RX.
static void lora_ping_loop(LoraLink &link)
{
	uint32_t seq = 0;
	uint32_t pongs = 0;
	uint32_t timeouts = 0;
	uint8_t buf[LORA_MSG_MAX];
	char expected[LORA_MSG_MAX];

	while (true) {
		int len = snprintf(reinterpret_cast<char *>(buf), sizeof(buf), "PING %" PRIu32, seq);
		esp_err_t err = link.send(buf, len);
		if (ESP_OK == err) {
			ESP_LOGI(TAG, "TX PING %" PRIu32 " ok", seq);
		} else {
			ESP_LOGE(TAG, "TX PING %" PRIu32 " failed: %s", seq, esp_err_to_name(err));
		}

		snprintf(expected, sizeof(expected), "PONG %" PRIu32, seq);
		TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(LORA_PONG_TIMEOUT_MS);
		bool got_pong = false;
		while ((ESP_OK == err) && !got_pong) {
			TickType_t now = xTaskGetTickCount();
			if (now >= deadline) {
				break;
			}
			size_t rx_len = 0;
			esp_err_t rx_err = link.receive(buf, sizeof(buf) - 1, &rx_len, pdTICKS_TO_MS(deadline - now));
			if (ESP_ERR_TIMEOUT == rx_err) {
				break;
			}
			if (ESP_OK != rx_err) {
				ESP_LOGW(TAG, "RX error: %s", esp_err_to_name(rx_err));
				continue;
			}
			buf[rx_len] = '\0';
			ESP_LOGI(TAG, "RX \"%s\" rssi=%.1f dBm snr=%.1f dB",
			         reinterpret_cast<char *>(buf), link.last_rssi(), link.last_snr());
			got_pong = (0 == strcmp(reinterpret_cast<char *>(buf), expected));
		}

		if (got_pong) {
			pongs++;
		} else {
			timeouts++;
			ESP_LOGW(TAG, "no %s", expected);
		}
		seq++;
		ESP_LOGI(TAG, "sent=%" PRIu32 " pong=%" PRIu32 " missed=%" PRIu32, seq, pongs, timeouts);
		vTaskDelay(pdMS_TO_TICKS(LORA_PING_PERIOD_MS));
	}
}
#endif

extern "C" void app_main(void)
{
	static NvState nv_state;
	[[maybe_unused]] const esp_err_t nv_err = init_nv_state(nv_state);

	static LoraLink link;
	esp_err_t err = link.init();
	if (ESP_OK != err) {
		ESP_LOGE(TAG, "LoRa init failed: %s", esp_err_to_name(err));
		return;
	}
#if OTA_PART_LORA_PING_TEST
	lora_ping_loop(link);
#else
	if (ESP_OK != nv_err) {
		// The update's progress could not be stored, so nothing may be flashed.
		ESP_LOGE(TAG, "no OTA without nv_state: %s", esp_err_to_name(nv_err));
		return;
	}
	static OtaLink ota(link, OTA_PART_DEVICE_ID);
	static OtaUpdate update(ota, nv_state);
	err = update.init();
	if (ESP_OK == err) {
		// Runs once per boot.
		err = update.run();
	}
	ESP_LOGI(TAG, "OTA process ended: %s, reset to run it again", esp_err_to_name(err));
#endif
}
