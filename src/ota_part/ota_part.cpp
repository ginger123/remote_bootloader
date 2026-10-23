#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "battery.hpp"
#include "nv_state.hpp"
#include "oled_display.hpp"
#include "boot_counter.hpp"
#include "lora_link.hpp"
#include "ota_link.hpp"
#include "ota_update.hpp"

static const char *TAG = "ota_part";

// ota_part must NEVER enter deep sleep (esp_deep_sleep_start() and the like), nor may any code it
// links. The bootloader starts main_app on every wake from deep sleep without verifying it, on the
// grounds that only a verified main_app can have gone to sleep (selected_boot_partition() in
// bootloader_components/main/bootloader_start.c). A wake of ota_part would start a main_app that
// may be missing, half written or damaged. To wait, use vTaskDelay() or light sleep; if ota_part
// ever has to deep-sleep, the bootloader has to run its full decision on a wake first.

// Which link test app_main() runs. Set to 1 for the raw LoRa ping test (backend side:
// lora_backend.ping_pong), 0 for the OTA process (lora_backend.ota_responder).
#define OTA_PART_LORA_PING_TEST 0

// Placeholder until the source of the device id is decided (docs/ota_protocol.md).
#define OTA_PART_DEVICE_ID 1

// Pause before the restart that follows a failure ota_part can't get past.
#define OTA_PART_ERROR_RESTART_DELAY_MS 10000
// Time between two runs of the OTA process while there is nothing to update.
#define OTA_PART_POLL_PERIOD_MS         60000
// Below this charge no OTA is started while main_app is bootable: a download takes long on LoRa,
// and a power loss halfway leaves no bootable main_app.
#define OTA_PART_MIN_BATTERY_PERCENT    20

#define OTA_PART_DISPLAY_TITLE_PAGE     0
#define OTA_PART_DISPLAY_PERCENT_PAGE   2
#define OTA_PART_DISPLAY_PERCENT_SCALE  2
#define OTA_PART_DISPLAY_BAR_PAGE       6
#define OTA_PART_DISPLAY_LINE_MAX       (OLED_DISPLAY_COLS + 1)
#define OTA_PART_PERCENT_MAX            100
#define OTA_PART_PERCENT_NONE           0xFF // no percent drawn yet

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

// OtaUpdate's progress callback; ctx is the OledDisplay. Redraws only when the percent changes: a
// frame takes about 25 ms on I2C, about half the air time of one DATA packet.
[[maybe_unused]] static void show_progress(void *ctx, uint32_t done_blocks, uint32_t total_blocks)
{
	static uint8_t shown_percent = OTA_PART_PERCENT_NONE;
	if (0 == total_blocks) {
		return;
	}
	const uint8_t percent = (uint8_t)((uint64_t)done_blocks * OTA_PART_PERCENT_MAX / total_blocks);
	if (shown_percent == percent) {
		return;
	}
	shown_percent = percent;

	OledDisplay *display = static_cast<OledDisplay *>(ctx);
	char line[OTA_PART_DISPLAY_LINE_MAX];
	display->clear();
	display->draw_text(0, OTA_PART_DISPLAY_TITLE_PAGE, "Updating main_app", 1);
	snprintf(line, sizeof(line), "%u%%", (unsigned)percent);
	display->draw_text(0, OTA_PART_DISPLAY_PERCENT_PAGE, line, OTA_PART_DISPLAY_PERCENT_SCALE);
	display->draw_bar(OTA_PART_DISPLAY_BAR_PAGE, percent);
	const esp_err_t err = display->flush();
	if (ESP_OK != err) {
		ESP_LOGW(TAG, "display flush failed: %s", esp_err_to_name(err));
	}
}

// ota_part runs unattended: nobody is there to reset it, so a failure it can't get past ends in a
// restart, after which the bootloader decides again.
[[noreturn]] static void restart_after_error(const char *what, esp_err_t err)
{
	ESP_LOGE(TAG, "%s: %s, restarting in %d ms", what, esp_err_to_name(err), OTA_PART_ERROR_RESTART_DELAY_MS);
	vTaskDelay(pdMS_TO_TICKS(OTA_PART_ERROR_RESTART_DELAY_MS));
	esp_restart();
}

// An unknown level (no battery circuit, USB power only, read error) allows the update: the unit runs
// unattended, and a sensor fault must not block its updates for good.
static bool battery_allows_update(Battery &battery)
{
	uint8_t percent = 0;
	const esp_err_t err = battery.read_percent(&percent);
	if (ESP_OK != err) {
		ESP_LOGW(TAG, "battery level unknown (%s), updating anyway", esp_err_to_name(err));
		return true;
	}
	if (OTA_PART_MIN_BATTERY_PERCENT > percent) {
		ESP_LOGI(TAG, "battery %u%% < %d%%", (unsigned)percent, OTA_PART_MIN_BATTERY_PERCENT);
		return false;
	}
	return true;
}

extern "C" void app_main(void)
{
	static NvState nv_state;
	[[maybe_unused]] const esp_err_t nv_err = init_nv_state(nv_state);

	// Informative only for now: nothing here depends on the count.
	// TODO: use
	static BootCounter boot_counter;
	esp_err_t err = boot_counter.init();
	if (ESP_OK == err) {
		ESP_LOGI(TAG, "boot count: %" PRIu32, boot_counter.get_count());
	} else {
		ESP_LOGW(TAG, "boot counter invalid: %s", esp_err_to_name(err));
	}

	// Not fatal: battery_allows_update() treats an unknown level as enough.
	static Battery battery;
	err = battery.init();
	if (ESP_OK != err) {
		ESP_LOGW(TAG, "battery unavailable: %s", esp_err_to_name(err));
	}

	// Not fatal: the display only shows the progress.
	static OledDisplay display;
	const esp_err_t display_err = display.init();
	if (ESP_OK == display_err) {
		display.draw_text(0, OTA_PART_DISPLAY_TITLE_PAGE, "ota_part", 1);
		err = display.flush();
		if (ESP_OK != err) {
			ESP_LOGW(TAG, "display flush failed: %s", esp_err_to_name(err));
		}
	} else {
		ESP_LOGW(TAG, "no display: %s", esp_err_to_name(display_err));
	}

	static LoraLink link;
	err = link.init();
	if (ESP_OK != err) {
		restart_after_error("LoRa init failed", err);
	}
#if OTA_PART_LORA_PING_TEST
	lora_ping_loop(link);
#else
	if (ESP_OK != nv_err) {
		// The update's progress could not be stored, so nothing may be flashed.
		restart_after_error("no OTA without nv_state", nv_err);
	}
	static OtaLink ota(link, OTA_PART_DEVICE_ID);
	static OtaUpdate update(ota, nv_state);
	err = update.init();
	if (ESP_OK != err) {
		restart_after_error("OTA init failed", err);
	}
	if (ESP_OK == display_err) {
		update.set_progress_callback(show_progress, &display);
	}
	// Before any VERSION_REQ, so a low battery costs no radio time. A damaged, half-written or
	// missing main_app is downloaded whatever the level: the unit has nothing else to run.
	bool bootable = false;
	err = update.is_installed_image_bootable(&bootable);
	if (ESP_OK != err) {
		restart_after_error("image check failed", err);
	}
	if (bootable && !battery_allows_update(battery)) {
		// TODO: tell the backend, e.g. UPDATE_COMPLETE with a REFUSED_LOW_BATTERY status (mirrored in
		// server/lora_backend/ota_protocol.py); for now it only sees no request.
		ESP_LOGW(TAG, "battery low, skipping the OTA and restarting into main_app");
		esp_restart();
	}
	while (true) {
		bool updated = false;
		err = update.run(&updated);
		if (ESP_OK != err) {
			restart_after_error("OTA process failed", err);
		}
		if (updated) {
			ESP_LOGI(TAG, "restarting for the bootloader to start the new main_app");
			esp_restart();
		}
		// Up to date, yet the bootloader did not start main_app (no image was ever installed, or
		// the image is not bootable): only a new version from the backend changes that.
		vTaskDelay(pdMS_TO_TICKS(OTA_PART_POLL_PERIOD_MS));
	}
#endif
}
