#include "esp_idf_hal.hpp"

#include <inttypes.h>
#include <limits.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

static const char *TAG = "esp_idf_hal";

// Without DMA the SPI peripheral moves at most 64 bytes per transaction, so longer
// RadioLib transfers are split. CS is held by RadioLib, so the radio sees one transfer.
#define ESP_IDF_HAL_SPI_CHUNK_BYTES (64)
#define ESP_IDF_HAL_SPI_MODE        0
#define ESP_IDF_HAL_US_PER_MS       (1000)

// RadioLib's pin-mode/level/edge constants are set to the ESP-IDF enum values, so the
// HAL can pass them straight to the gpio driver.
EspIdfHal::EspIdfHal(spi_host_device_t host, int sck, int miso, int mosi, int clock_hz)
    : RadioLibHal(GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, 0, 1, GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE),
      host_(host), sck_(sck), miso_(miso), mosi_(mosi), clock_hz_(clock_hz)
{
}

void EspIdfHal::init()
{
    spiBegin();
}

void EspIdfHal::term()
{
    spiEnd();
}

void EspIdfHal::pinMode(uint32_t pin, uint32_t mode)
{
    if (RADIOLIB_NC == pin) {
        return;
    }
    gpio_config_t conf = {};
    conf.pin_bit_mask = 1ULL << pin;
    conf.mode = static_cast<gpio_mode_t>(mode);
    conf.pull_up_en = GPIO_PULLUP_DISABLE;
    conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    conf.intr_type = GPIO_INTR_DISABLE;
    esp_err_t err = gpio_config(&conf);
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "gpio_config(%" PRIu32 "): %s", pin, esp_err_to_name(err));
    }
}

void EspIdfHal::digitalWrite(uint32_t pin, uint32_t value)
{
    if (RADIOLIB_NC == pin) {
        return;
    }
    gpio_set_level(static_cast<gpio_num_t>(pin), value);
}

uint32_t EspIdfHal::digitalRead(uint32_t pin)
{
    if (RADIOLIB_NC == pin) {
        return 0;
    }
    return gpio_get_level(static_cast<gpio_num_t>(pin));
}

void EspIdfHal::attachInterrupt(uint32_t interrupt_num, void (*interrupt_cb)(void), uint32_t mode)
{
    if (RADIOLIB_NC == interrupt_num) {
        return;
    }
    gpio_num_t pin = static_cast<gpio_num_t>(interrupt_num);

    // The ISR service is shared by all GPIOs; it is already installed if someone else got there first.
    esp_err_t err = gpio_install_isr_service(0);
    if ((ESP_OK != err) && (ESP_ERR_INVALID_STATE != err)) {
        ESP_LOGE(TAG, "gpio_install_isr_service: %s", esp_err_to_name(err));
        return;
    }
    err = gpio_set_intr_type(pin, static_cast<gpio_int_type_t>(mode));
    if (ESP_OK == err) {
        // RadioLib callbacks take no argument; the driver passes NULL to it.
        err = gpio_isr_handler_add(pin, reinterpret_cast<gpio_isr_t>(interrupt_cb), nullptr);
    }
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "attachInterrupt(%" PRIu32 "): %s", interrupt_num, esp_err_to_name(err));
    }
}

void EspIdfHal::detachInterrupt(uint32_t interrupt_num)
{
    if (RADIOLIB_NC == interrupt_num) {
        return;
    }
    gpio_num_t pin = static_cast<gpio_num_t>(interrupt_num);
    gpio_isr_handler_remove(pin);
    gpio_set_intr_type(pin, GPIO_INTR_DISABLE);
}

void EspIdfHal::delay(RadioLibTime_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

void EspIdfHal::delayMicroseconds(RadioLibTime_t us)
{
    esp_rom_delay_us(us);
}

RadioLibTime_t EspIdfHal::millis()
{
    return static_cast<RadioLibTime_t>(esp_timer_get_time() / ESP_IDF_HAL_US_PER_MS);
}

RadioLibTime_t EspIdfHal::micros()
{
    return static_cast<RadioLibTime_t>(esp_timer_get_time());
}

long EspIdfHal::pulseIn(uint32_t pin, uint32_t state, RadioLibTime_t timeout)
{
    if (RADIOLIB_NC == pin) {
        return 0;
    }
    RadioLibTime_t start = micros();
    while (state == digitalRead(pin)) {
        if ((micros() - start) > timeout) {
            return 0;
        }
    }
    return static_cast<long>(micros() - start);
}

// RadioLib calls this while it busy-waits for TX done. RadioLib's default does nothing, so a
// long packet (seconds at SF12) would starve the idle task and trip the task watchdog.
void EspIdfHal::yield()
{
    vTaskDelay(1);
}

void EspIdfHal::spiBegin()
{
    if (nullptr != device_) {
        return;
    }
    spi_bus_config_t bus = {};
    bus.mosi_io_num = mosi_;
    bus.miso_io_num = miso_;
    bus.sclk_io_num = sck_;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = ESP_IDF_HAL_SPI_CHUNK_BYTES;
    esp_err_t err = spi_bus_initialize(host_, &bus, SPI_DMA_DISABLED);
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "spi_bus_initialize: %s", esp_err_to_name(err));
        return;
    }

    spi_device_interface_config_t dev = {};
    dev.mode = ESP_IDF_HAL_SPI_MODE;
    dev.clock_speed_hz = clock_hz_;
    dev.spics_io_num = -1;
    dev.queue_size = 1;
    err = spi_bus_add_device(host_, &dev, &device_);
    if (ESP_OK != err) {
        ESP_LOGE(TAG, "spi_bus_add_device: %s", esp_err_to_name(err));
        device_ = nullptr;
        spi_bus_free(host_);
    }
}

void EspIdfHal::spiBeginTransaction()
{
}

void EspIdfHal::spiTransfer(uint8_t *out, size_t len, uint8_t *in)
{
    if (nullptr == device_) {
        return;
    }
    size_t done = 0;
    while (done < len) {
        size_t chunk = len - done;
        if (chunk > ESP_IDF_HAL_SPI_CHUNK_BYTES) {
            chunk = ESP_IDF_HAL_SPI_CHUNK_BYTES;
        }
        spi_transaction_t t = {};
        t.length = chunk * CHAR_BIT;  // in bits
        t.tx_buffer = out + done;
        t.rx_buffer = (nullptr != in) ? (in + done) : nullptr;
        esp_err_t err = spi_device_polling_transmit(device_, &t);
        if (ESP_OK != err) {
            ESP_LOGE(TAG, "spi_device_polling_transmit: %s", esp_err_to_name(err));
            return;
        }
        done += chunk;
    }
}

void EspIdfHal::spiEndTransaction()
{
}

void EspIdfHal::spiEnd()
{
    if (nullptr == device_) {
        return;
    }
    spi_bus_remove_device(device_);
    device_ = nullptr;
    spi_bus_free(host_);
}
