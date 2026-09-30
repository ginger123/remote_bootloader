#include <stdint.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "backend";

#define BACKEND_HEARTBEAT_MS 1000

extern "C" void app_main(void)
{
    // Placeholder until the LoRa link to ota_part is implemented.
    uint32_t counter = 0;
    while (true) {
        ESP_LOGI(TAG, "Counter: %" PRIu32, counter++);
        vTaskDelay(pdMS_TO_TICKS(BACKEND_HEARTBEAT_MS));
    }
}
