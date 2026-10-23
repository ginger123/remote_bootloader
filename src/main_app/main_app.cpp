#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "main_app";

// White LED on the Heltec V3, active HIGH. A short flash rather than 50% duty
// keeps the drain low on battery.
#define LED_GPIO               GPIO_NUM_35
#define LED_ON_MS              100
#define LED_OFF_MS             900
#define LED_TASK_STACK         2048
#define LED_TASK_PRIO          1

// Own task so the heartbeat keeps going whatever app_main does.
static void led_task(void *arg)
{
    (void)arg;
    while (true) {
        gpio_set_level(LED_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(LED_ON_MS));
        gpio_set_level(LED_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(LED_OFF_MS));
    }
}

static esp_err_t led_start(void)
{
    const gpio_config_t led_cfg = {
        .pin_bit_mask = 1ULL << LED_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&led_cfg), TAG, "led gpio");
    if (pdPASS != xTaskCreate(led_task, "led", LED_TASK_STACK, NULL, LED_TASK_PRIO, NULL)) {
        ESP_LOGE(TAG, "led task create failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

extern "C" void app_main(void)
{
    ESP_ERROR_CHECK(led_start());
}
