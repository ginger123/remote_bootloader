#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include <RadioLib.h>
#include "esp_idf_hal.hpp"

// SX1262 wiring, per board. The board is chosen with a LORA_LINK_BOARD_* build flag
// (lora_board_flag in platformio.ini), so either board can be either unit.
#if defined(LORA_LINK_BOARD_HELTEC_V3)
// Heltec WiFi LoRa 32 V3 (ESP32-S3): SX1262 on the board, wired by Heltec (schematic and the
// Arduino variant's pins_arduino.h, which calls DIO1 "DIO0"). The pins aren't the FSPI IO_MUX
// pins, so they go through the GPIO matrix, which is fine at this SPI clock.
#define LORA_LINK_SPI_HOST  SPI2_HOST
#define LORA_LINK_PIN_SCK   9
#define LORA_LINK_PIN_MISO  11
#define LORA_LINK_PIN_MOSI  10
#define LORA_LINK_PIN_CS    8
#define LORA_LINK_PIN_DIO1  14
#define LORA_LINK_PIN_RST   12
#define LORA_LINK_PIN_BUSY  13
// The board's TCXO is powered from DIO3 at 1.8 V; a wrong value fails begin() with -706/-707.
#define LORA_LINK_TCXO_VOLTAGE 1.8f
#elif defined(LORA_LINK_BOARD_NODEMCU_SX1262)
// NodeMCU-32S (ESP32) with an external SX1262 module on VSPI.
#define LORA_LINK_SPI_HOST  SPI3_HOST  // VSPI, the Arduino default SPI bus
#define LORA_LINK_PIN_SCK   18
#define LORA_LINK_PIN_MISO  19
#define LORA_LINK_PIN_MOSI  23
#define LORA_LINK_PIN_CS    5
#define LORA_LINK_PIN_DIO1  33
#define LORA_LINK_PIN_RST   14
#define LORA_LINK_PIN_BUSY  32
// RadioLib's default, what this module has always run with.
#define LORA_LINK_TCXO_VOLTAGE 1.6f
#else
#error "Select the LoRa board with a LORA_LINK_BOARD_* build flag (lora_board_flag in platformio.ini)"
#endif
// DIO2 drives the RF switch on both boards; RadioLib's begin() enables that by default.
#define LORA_LINK_SPI_HZ    (2000000) //2Mhz

// Israel's licensed ISM band for LoRa is 917-920 MHz. BW and SF are set for speed over range:
// about 16x faster than RadioLib's defaults (125 kHz, SF9) for about 11 dB less sensitivity.
// The rest are RadioLib's defaults, spelled out because begin() takes the TCXO voltage after
// them. Both sides must match.
#define LORA_LINK_FREQ_MHZ  917.5f
#define LORA_LINK_BW_KHZ    500.0f
#define LORA_LINK_SF        7
#define LORA_LINK_CR        7  // 4/7
#define LORA_LINK_SYNC_WORD RADIOLIB_SX126X_SYNC_WORD_PRIVATE
#define LORA_LINK_POWER_DBM 10
#define LORA_LINK_PREAMBLE_LEN 8

// Largest LoRa payload the SX1262 supports.
#define LORA_LINK_MAX_PAYLOAD (255)

/**
 * Half-duplex LoRa link over an SX1262.
 *
 * The radio sits in receive mode whenever it isn't transmitting. Only one instance may
 * exist: the DIO1 interrupt callback that RadioLib takes has no argument, so it signals
 * a file-static semaphore.
 *
 * TODO: keep this API, but add an RX task owned by LoraLink (created in init()). The task
 * blocks on DIO1, reads each packet out of the radio right away, and pushes it onto a
 * static FreeRTOS queue; receive() then just pops from that queue. Today a packet that
 * arrives before receive() reads the previous one overwrites it in the radio's buffer and
 * is lost silently. send() must coordinate with the task (e.g. a mutex) since both use the
 * radio.
 */
class LoraLink {
public:
    LoraLink();

    LoraLink(const LoraLink &) = delete;
    LoraLink &operator=(const LoraLink &) = delete;

    /** Initialize SPI and the radio, then start receiving. */
    esp_err_t init();

    /** Transmit one packet (blocks until sent), then go back to receiving. */
    esp_err_t send(const uint8_t *data, size_t len);

    /**
     * Wait up to timeout_ms for a packet and copy it into buf.
     *
     * @return ESP_ERR_TIMEOUT if nothing arrived, ESP_ERR_INVALID_SIZE if the packet is
     *         larger than cap (it is dropped), ESP_FAIL on a radio/CRC error.
     */
    esp_err_t receive(uint8_t *buf, size_t cap, size_t *out_len, uint32_t timeout_ms);

    /** RSSI (dBm) of the last received packet. */
    float last_rssi() const { return last_rssi_; }

    /** SNR (dB) of the last received packet. */
    float last_snr() const { return last_snr_; }

private:
    esp_err_t start_receive();

    EspIdfHal hal_;
    Module module_;
    SX1262 radio_;
    bool initialized_ = false;
    float last_rssi_ = 0.0f;
    float last_snr_ = 0.0f;
};
