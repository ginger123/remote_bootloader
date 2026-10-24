#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "driver/i2c_master.h"

#define OLED_DISPLAY_WIDTH      128
#define OLED_DISPLAY_HEIGHT     64
// The SSD1306 addresses its RAM in pages: rows of 8 pixels, one byte per column.
#define OLED_DISPLAY_PAGE_ROWS  8
#define OLED_DISPLAY_PAGES      (OLED_DISPLAY_HEIGHT / OLED_DISPLAY_PAGE_ROWS)
// Character cell at scale 1: a 5x7 glyph plus one blank column. 21 characters per line.
#define OLED_DISPLAY_CHAR_WIDTH 6
#define OLED_DISPLAY_COLS       (OLED_DISPLAY_WIDTH / OLED_DISPLAY_CHAR_WIDTH)

/**
 * The front unit's 128x64 SSD1306 OLED. Drawing goes to a frame buffer in RAM; flush() sends it.
 *
 * Only the Heltec WiFi LoRa 32 V3 has the display; on other boards init() returns
 * ESP_ERR_NOT_SUPPORTED and flush() fails with ESP_ERR_INVALID_STATE.
 */
class OledDisplay {
public:
    OledDisplay() = default;
    OledDisplay(const OledDisplay &) = delete;
    OledDisplay &operator=(const OledDisplay &) = delete;

    /** Power the display, set up the I2C bus and the panel, and switch it on. */
    esp_err_t init();

    /** Blank the frame buffer. */
    void clear();

    /**
     * Draw text into the frame buffer; what does not fit the line is cut off. Characters outside
     * printable ASCII are drawn as '?'.
     *
     * @param col   first character cell, in cells of the given scale.
     * @param page  top row, in pages of 8 pixels.
     * @param scale 1 for 6x8 cells, 2 for 12x16, ...
     */
    void draw_text(uint8_t col, uint8_t page, const char *text, uint8_t scale);

    /** Draw a full-width progress bar one page high, filled to percent (0..100). */
    void draw_bar(uint8_t page, uint8_t percent);

    /** Send the frame buffer to the display. */
    esp_err_t flush();

private:
    void set_pixel(uint32_t x, uint32_t y);

    i2c_master_bus_handle_t bus_ = nullptr;
    esp_lcd_panel_io_handle_t io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    uint8_t buf_[OLED_DISPLAY_PAGES * OLED_DISPLAY_WIDTH] = {};
};
