#pragma once

#include <stdint.h>
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"

/**
 * Battery level of the front unit, read through the board's switched voltage divider.
 *
 * Only the Heltec WiFi LoRa 32 V3.2 has the divider; on other boards init() returns
 * ESP_ERR_NOT_SUPPORTED and every read fails with ESP_ERR_INVALID_STATE.
 */
class Battery {
public:
    Battery() = default;
    Battery(const Battery &) = delete;
    Battery &operator=(const Battery &) = delete;

    /** Set up the ADC channel, its calibration and the divider's enable GPIO. */
    esp_err_t init();

    /** @param[out] mv battery voltage in mV. */
    esp_err_t read_mv(uint32_t *mv);

    /**
     * @param[out] percent estimated charge, 0..100.
     * @return ESP_ERR_NOT_FOUND if no battery is connected (USB power only).
     */
    esp_err_t read_percent(uint8_t *percent);

    /** Estimated charge of a 1S LiPo at mv, 0..100. */
    static uint8_t percent(uint32_t mv);

private:
    adc_oneshot_unit_handle_t adc_ = nullptr;
    adc_cali_handle_t cali_ = nullptr;
};
