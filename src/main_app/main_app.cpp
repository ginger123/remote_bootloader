#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "oled_display.hpp"

static const char *TAG = "main_app";

// Shown on the display only. Unrelated to the OTA version the backend assigns to the image.
#define MAIN_APP_DISPLAY_VERSION "1.0.0"

// White LED on the Heltec V3, active HIGH. A short flash rather than 50% duty
// keeps the drain low on battery.
#define LED_GPIO               GPIO_NUM_35
#define LED_ON_MS              100
#define LED_OFF_MS             900
#define LED_TASK_STACK         2048
#define LED_TASK_PRIO          1

#define DISPLAY_PERIOD_MS      1000
#define DISPLAY_TASK_STACK     3072
#define DISPLAY_TASK_PRIO      1
#define DISPLAY_LINE_MAX       (OLED_DISPLAY_COLS + 1)
#define DISPLAY_TITLE_PAGE     0
#define DISPLAY_COUNTER_PAGE   3
#define DISPLAY_COUNTER_SCALE  2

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

// Version and seconds since start, redrawn once a second. vTaskDelayUntil keeps the count from
// drifting by the time a redraw takes.
static void display_task(void *arg)
{
    OledDisplay *display = static_cast<OledDisplay *>(arg);
    char line[DISPLAY_LINE_MAX];
    uint32_t seconds = 0;
    TickType_t last_wake = xTaskGetTickCount();
    while (true) {
        display->clear();
        display->draw_text(0, DISPLAY_TITLE_PAGE, "main_app v" MAIN_APP_DISPLAY_VERSION, 1);
        snprintf(line, sizeof(line), "%" PRIu32, seconds);
        display->draw_text(0, DISPLAY_COUNTER_PAGE, line, DISPLAY_COUNTER_SCALE);
        const esp_err_t err = display->flush();
        if (ESP_OK != err) {
            ESP_LOGW(TAG, "display flush failed: %s", esp_err_to_name(err));
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(DISPLAY_PERIOD_MS));
        seconds++;
    }
}

static esp_err_t display_start(void)
{
    static OledDisplay display;
    ESP_RETURN_ON_ERROR(display.init(), TAG, "display init");
    if (pdPASS != xTaskCreate(display_task, "display", DISPLAY_TASK_STACK, &display, DISPLAY_TASK_PRIO, NULL)) {
        ESP_LOGE(TAG, "display task create failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

extern "C" void app_main(void)
{
    ESP_ERROR_CHECK(led_start());
    // Not fatal: the heartbeat LED still shows that main_app runs.
    const esp_err_t err = display_start();
    if (ESP_OK != err) {
        ESP_LOGW(TAG, "no display: %s", esp_err_to_name(err));
    }
}
