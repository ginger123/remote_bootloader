#pragma once

#include <stddef.h>
#include <stdint.h>
#include "driver/spi_master.h"
#include <RadioLib.h>

/**
 * RadioLib HAL on ESP-IDF drivers (spi_master, gpio, esp_timer).
 *
 * RadioLib's own ESP-IDF example HAL writes SPI registers directly; this one uses the
 * driver APIs instead. Chip select is not given to the SPI driver: RadioLib toggles it
 * itself through digitalWrite() around each command.
 */
class EspIdfHal : public RadioLibHal {
public:
    EspIdfHal(spi_host_device_t host, int sck, int miso, int mosi, int clock_hz);

    void init() override;
    void term() override;

    void pinMode(uint32_t pin, uint32_t mode) override;
    void digitalWrite(uint32_t pin, uint32_t value) override;
    uint32_t digitalRead(uint32_t pin) override;
    void attachInterrupt(uint32_t interrupt_num, void (*interrupt_cb)(void), uint32_t mode) override;
    void detachInterrupt(uint32_t interrupt_num) override;

    void delay(RadioLibTime_t ms) override;
    void delayMicroseconds(RadioLibTime_t us) override;
    RadioLibTime_t millis() override;
    RadioLibTime_t micros() override;
    long pulseIn(uint32_t pin, uint32_t state, RadioLibTime_t timeout) override;
    void yield() override;

    void spiBegin() override;
    void spiBeginTransaction() override;
    void spiTransfer(uint8_t *out, size_t len, uint8_t *in) override;
    void spiEndTransaction() override;
    void spiEnd() override;

private:
    spi_host_device_t host_;
    int sck_;
    int miso_;
    int mosi_;
    int clock_hz_;
    spi_device_handle_t device_ = nullptr;
};
