#include "battery.hpp"

#include <inttypes.h>
#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "battery";

#if defined(LORA_LINK_BOARD_HELTEC_V3)
// Heltec WiFi LoRa 32 V3.2: VBAT -> 390k/100k divider -> GPIO1 (ADC1_CH0).
// GPIO37 (ADC_Ctrl) switches the divider; HIGH enables it on V3.2 (LOW on V3.0/V3.1).
#define BATTERY_SUPPORTED     1
#define BATTERY_ADC_UNIT      ADC_UNIT_1
#define BATTERY_ADC_CHANNEL   ADC_CHANNEL_0
#define BATTERY_CTRL_GPIO     GPIO_NUM_37
#define BATTERY_CTRL_ON_LEVEL 1
#define BATTERY_DIVIDER_NUM   490
#define BATTERY_DIVIDER_DEN   100
#else
#define BATTERY_SUPPORTED     0
#endif

#define BATTERY_ADC_ATTEN      ADC_ATTEN_DB_12
#define BATTERY_SETTLE_MS      10
#define BATTERY_SAMPLES        16
// Below this there is no cell on the connector (USB power only).
#define BATTERY_MV_NOT_PRESENT 2500

typedef struct {
    uint32_t mv;
    uint8_t percent;
} battery_point_t;

// Typical 1S LiPo resting-voltage curve, descending. A straight line would
// overstate the charge in the flat middle of the discharge.
static const battery_point_t battery_curve[] = {
    {4200, 100}, {4100, 90}, {4000, 78}, {3900, 64}, {3800, 50}, {3750, 40},
    {3700, 30},  {3650, 20}, {3600, 10}, {3450, 5},  {3300, 0},
};
#define BATTERY_CURVE_LEN (sizeof(battery_curve) / sizeof(battery_curve[0]))

esp_err_t Battery::init()
{
#if BATTERY_SUPPORTED
    const gpio_config_t ctrl_cfg = {
        .pin_bit_mask = 1ULL << BATTERY_CTRL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&ctrl_cfg), TAG, "ctrl gpio");
    ESP_RETURN_ON_ERROR(gpio_set_level(BATTERY_CTRL_GPIO, !BATTERY_CTRL_ON_LEVEL), TAG, "ctrl off");

    const adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = BATTERY_ADC_UNIT,
        .clk_src = ADC_RTC_CLK_SRC_DEFAULT,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&unit_cfg, &adc_), TAG, "adc unit");

    const adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = BATTERY_ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(adc_, BATTERY_ADC_CHANNEL, &chan_cfg), TAG, "adc channel");

    const adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = BATTERY_ADC_UNIT,
        .chan = BATTERY_ADC_CHANNEL,
        .atten = BATTERY_ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(adc_cali_create_scheme_curve_fitting(&cali_cfg, &cali_), TAG, "adc cali");
    return ESP_OK;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t Battery::read_mv(uint32_t *mv)
{
#if BATTERY_SUPPORTED
    if ((nullptr == adc_) || (nullptr == cali_)) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_ERROR(gpio_set_level(BATTERY_CTRL_GPIO, BATTERY_CTRL_ON_LEVEL), TAG, "ctrl on");
    vTaskDelay(pdMS_TO_TICKS(BATTERY_SETTLE_MS));

    esp_err_t err = ESP_OK;
    uint32_t sum_mv = 0;
    for (int i = 0; i < BATTERY_SAMPLES; i++) {
        int pin_mv = 0;
        err = adc_oneshot_get_calibrated_result(adc_, cali_, BATTERY_ADC_CHANNEL, &pin_mv);
        if (ESP_OK != err) {
            break;
        }
        sum_mv += (uint32_t)pin_mv;
    }

    // Switch the divider off even after a failed read: it drains the battery while on.
    const esp_err_t off_err = gpio_set_level(BATTERY_CTRL_GPIO, !BATTERY_CTRL_ON_LEVEL);
    ESP_RETURN_ON_ERROR(err, TAG, "adc read");
    ESP_RETURN_ON_ERROR(off_err, TAG, "ctrl off");

    *mv = (sum_mv / BATTERY_SAMPLES) * BATTERY_DIVIDER_NUM / BATTERY_DIVIDER_DEN;
    return ESP_OK;
#else
    (void)mv;
    return ESP_ERR_INVALID_STATE;
#endif
}

esp_err_t Battery::read_percent(uint8_t *percent)
{
    uint32_t mv = 0;
    ESP_RETURN_ON_ERROR(read_mv(&mv), TAG, "read");
    if (BATTERY_MV_NOT_PRESENT > mv) {
        ESP_LOGW(TAG, "no battery (%" PRIu32 " mV)", mv);
        return ESP_ERR_NOT_FOUND;
    }
    *percent = Battery::percent(mv);
    ESP_LOGI(TAG, "%" PRIu32 " mV, %u%%", mv, (unsigned)*percent);
    return ESP_OK;
}

uint8_t Battery::percent(uint32_t mv)
{
    if (mv >= battery_curve[0].mv) {
        return battery_curve[0].percent;
    }
    for (size_t i = 1; i < BATTERY_CURVE_LEN; i++) {
        const battery_point_t *hi = &battery_curve[i - 1];
        const battery_point_t *lo = &battery_curve[i];
        if (mv >= lo->mv) {
            return (uint8_t)(lo->percent + (mv - lo->mv) * (hi->percent - lo->percent) / (hi->mv - lo->mv));
        }
    }
    return battery_curve[BATTERY_CURVE_LEN - 1].percent;
}
