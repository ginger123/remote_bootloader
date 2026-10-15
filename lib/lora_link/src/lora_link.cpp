#include "lora_link.hpp"

#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_log.h"

static const char *TAG = "lora_link";

// Given by the DIO1 ISR. Both RX-done and TX-done raise DIO1.
static StaticSemaphore_t s_dio1_sem_buf;
static SemaphoreHandle_t s_dio1_sem = nullptr;

static void IRAM_ATTR on_dio1(void)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_dio1_sem, &woken);
    portYIELD_FROM_ISR(woken);
}

LoraLink::LoraLink()
    : hal_(LORA_LINK_SPI_HOST, LORA_LINK_PIN_SCK, LORA_LINK_PIN_MISO, LORA_LINK_PIN_MOSI, LORA_LINK_SPI_HZ),
      module_(&hal_, LORA_LINK_PIN_CS, LORA_LINK_PIN_DIO1, LORA_LINK_PIN_RST, LORA_LINK_PIN_BUSY),
      radio_(&module_)
{
}

esp_err_t LoraLink::init()
{
    if (initialized_) {
        return ESP_OK;
    }
    if (nullptr == s_dio1_sem) {
        s_dio1_sem = xSemaphoreCreateBinaryStatic(&s_dio1_sem_buf);
    }

    int16_t state = radio_.begin(LORA_LINK_FREQ_MHZ, LORA_LINK_BW_KHZ, LORA_LINK_SF, LORA_LINK_CR,
                                 LORA_LINK_SYNC_WORD, LORA_LINK_POWER_DBM, LORA_LINK_PREAMBLE_LEN,
                                 LORA_LINK_TCXO_VOLTAGE);
    if (RADIOLIB_ERR_NONE != state) {
        ESP_LOGE(TAG, "radio begin failed, RadioLib code %d", state);
        return ESP_FAIL;
    }
    state = radio_.setRxBoostedGainMode(LORA_LINK_RX_BOOSTED_GAIN);
    if (RADIOLIB_ERR_NONE != state) {
        ESP_LOGE(TAG, "setRxBoostedGainMode failed, RadioLib code %d", state);
        return ESP_FAIL;
    }
    radio_.setPacketReceivedAction(on_dio1);

    esp_err_t err = start_receive();
    if (ESP_OK != err) {
        return err;
    }
    initialized_ = true;
    ESP_LOGI(TAG, "SX1262 ready at %.1f MHz, BW %.0f kHz, SF%d, CR 4/%d, preamble %d, %d dBm, boosted RX %d, "
             "TCXO %.1f V", LORA_LINK_FREQ_MHZ, LORA_LINK_BW_KHZ, LORA_LINK_SF, LORA_LINK_CR,
             LORA_LINK_PREAMBLE_LEN, LORA_LINK_POWER_DBM, (int)LORA_LINK_RX_BOOSTED_GAIN, LORA_LINK_TCXO_VOLTAGE);
    return ESP_OK;
}

uint32_t LoraLink::time_on_air_ms(size_t len)
{
    // RadioLib returns microseconds.
    return (uint32_t)((radio_.getTimeOnAir(len) + 999) / 1000);
}

esp_err_t LoraLink::start_receive()
{
    // Drop an interrupt left over from the previous operation (e.g. TX done), so the
    // next take only returns for a received packet.
    xSemaphoreTake(s_dio1_sem, 0);
    int16_t state = radio_.startReceive();
    if (RADIOLIB_ERR_NONE != state) {
        ESP_LOGE(TAG, "startReceive failed, RadioLib code %d", state);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t LoraLink::send(const uint8_t *data, size_t len)
{
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if ((nullptr == data) || (0 == len) || (len > LORA_LINK_MAX_PAYLOAD)) {
        return ESP_ERR_INVALID_ARG;
    }

    // transmit() leaves receive mode and blocks until TX done.
    int16_t state = radio_.transmit(data, len);
    esp_err_t err = start_receive();
    if (RADIOLIB_ERR_NONE != state) {
        ESP_LOGE(TAG, "transmit failed, RadioLib code %d", state);
        return ESP_FAIL;
    }
    return err;
}

esp_err_t LoraLink::receive(uint8_t *buf, size_t cap, size_t *out_len, uint32_t timeout_ms)
{
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if ((nullptr == buf) || (nullptr == out_len)) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_len = 0;

    if (pdTRUE != xSemaphoreTake(s_dio1_sem, pdMS_TO_TICKS(timeout_ms))) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = ESP_OK;
    size_t len = radio_.getPacketLength();
    if (len > cap) {
        ESP_LOGW(TAG, "dropping %u-byte packet, buffer is %u", (unsigned)len, (unsigned)cap);
        err = ESP_ERR_INVALID_SIZE;
    } else {
        int16_t state = radio_.readData(buf, len);
        if (RADIOLIB_ERR_NONE == state) {
            *out_len = len;
            last_rssi_ = radio_.getRSSI();
            last_snr_ = radio_.getSNR();
        } else {
            ESP_LOGW(TAG, "readData failed, RadioLib code %d", state);
            err = ESP_FAIL;
        }
    }

    // readData() leaves the radio in standby.
    esp_err_t rx_err = start_receive();
    return (ESP_OK != err) ? err : rx_err;
}
