#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nv_state.hpp"

static void init_nv_state(NvState &nv_state)
{
	esp_err_t err = nv_state.init();
	if (err != ESP_OK) {
		printf("[OTA_PART] nv_state invalid: %s\r\n", esp_err_to_name(err));
		return;
	}
	const uint8_t *sha = nv_state.get_sha256();
	printf("[OTA_PART] nv_state: in_update=%d ver=%" PRIu32 " sector=%" PRIu32 "/%" PRIu32 " sha256=%02x%02x%02x%02x...\r\n",
	       nv_state.is_in_update(), nv_state.get_ver_number(),
	       nv_state.get_sector_num(), nv_state.get_total_sectors(),
	       sha[0], sha[1], sha[2], sha[3]);
}

extern "C" void app_main(void)
{
	static NvState nv_state;
	init_nv_state(nv_state);

	unsigned long counter = 0;
	while (true) {
		printf("[OTA_PART] Counter: %lu\r\n", counter++);
		vTaskDelay(pdMS_TO_TICKS(1000));
	}
}
