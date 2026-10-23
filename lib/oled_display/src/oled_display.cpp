#include "oled_display.hpp"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_log.h"
#include "font5x7.h"

static const char *TAG = "oled_display";

#if defined(LORA_LINK_BOARD_HELTEC_V3)
// Heltec WiFi LoRa 32 V3: SSD1306 on I2C, powered through Vext, which GPIO36 switches on when LOW.
#define OLED_DISPLAY_SUPPORTED      1
#define OLED_DISPLAY_VEXT_GPIO      GPIO_NUM_36
#define OLED_DISPLAY_VEXT_ON_LEVEL  0
#define OLED_DISPLAY_SDA_GPIO       GPIO_NUM_17
#define OLED_DISPLAY_SCL_GPIO       GPIO_NUM_18
#define OLED_DISPLAY_RST_GPIO       GPIO_NUM_21
#else
#define OLED_DISPLAY_SUPPORTED      0
#endif

#define OLED_DISPLAY_I2C_PORT       I2C_NUM_0
#define OLED_DISPLAY_I2C_ADDR       0x3C
#define OLED_DISPLAY_I2C_HZ         400000
#define OLED_DISPLAY_I2C_GLITCH_CNT 7
// SSD1306 I2C framing: one control byte, whose bit 6 tells data from command.
#define OLED_DISPLAY_CONTROL_BYTES  1
#define OLED_DISPLAY_DC_BIT_OFFSET  6
#define OLED_DISPLAY_CMD_BITS       8
#define OLED_DISPLAY_PARAM_BITS     8
#define OLED_DISPLAY_BITS_PER_PIXEL 1
// Time for the display's supply to settle after Vext is switched on.
#define OLED_DISPLAY_POWER_UP_MS    50

#define OLED_DISPLAY_PERCENT_MAX    100
// Gap in pixels between the progress bar's outline and its fill.
#define OLED_DISPLAY_BAR_INSET      2

esp_err_t OledDisplay::init()
{
#if OLED_DISPLAY_SUPPORTED
    const gpio_config_t vext_cfg = {
        .pin_bit_mask = 1ULL << OLED_DISPLAY_VEXT_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&vext_cfg), TAG, "vext gpio");
    ESP_RETURN_ON_ERROR(gpio_set_level(OLED_DISPLAY_VEXT_GPIO, OLED_DISPLAY_VEXT_ON_LEVEL), TAG, "vext on");
    vTaskDelay(pdMS_TO_TICKS(OLED_DISPLAY_POWER_UP_MS));

    // Fields assigned one by one: the config structs hold unions, which C++ designated
    // initializers handle poorly.
    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = OLED_DISPLAY_I2C_PORT;
    bus_cfg.sda_io_num = OLED_DISPLAY_SDA_GPIO;
    bus_cfg.scl_io_num = OLED_DISPLAY_SCL_GPIO;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = OLED_DISPLAY_I2C_GLITCH_CNT;
    bus_cfg.flags.enable_internal_pullup = true;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &bus_), TAG, "i2c bus");

    esp_lcd_panel_io_i2c_config_t io_cfg = {};
    io_cfg.dev_addr = OLED_DISPLAY_I2C_ADDR;
    io_cfg.control_phase_bytes = OLED_DISPLAY_CONTROL_BYTES;
    io_cfg.dc_bit_offset = OLED_DISPLAY_DC_BIT_OFFSET;
    io_cfg.lcd_cmd_bits = OLED_DISPLAY_CMD_BITS;
    io_cfg.lcd_param_bits = OLED_DISPLAY_PARAM_BITS;
    io_cfg.scl_speed_hz = OLED_DISPLAY_I2C_HZ;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c_v2(bus_, &io_cfg, &io_), TAG, "panel io");

    esp_lcd_panel_ssd1306_config_t ssd1306_cfg = {};
    ssd1306_cfg.height = OLED_DISPLAY_HEIGHT;
    esp_lcd_panel_dev_config_t panel_cfg = {};
    panel_cfg.reset_gpio_num = OLED_DISPLAY_RST_GPIO;
    panel_cfg.bits_per_pixel = OLED_DISPLAY_BITS_PER_PIXEL;
    panel_cfg.vendor_config = &ssd1306_cfg;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ssd1306(io_, &panel_cfg, &panel_), TAG, "panel");

    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel_), TAG, "panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel_), TAG, "panel init");
    clear();
    ESP_RETURN_ON_ERROR(flush(), TAG, "first frame");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel_, true), TAG, "panel on");
    return ESP_OK;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

void OledDisplay::clear()
{
    memset(buf_, 0, sizeof(buf_));
}

void OledDisplay::set_pixel(uint32_t x, uint32_t y)
{
    if ((x >= OLED_DISPLAY_WIDTH) || (y >= OLED_DISPLAY_HEIGHT)) {
        return;
    }
    buf_[(y / OLED_DISPLAY_PAGE_ROWS) * OLED_DISPLAY_WIDTH + x] |= (uint8_t)(1u << (y % OLED_DISPLAY_PAGE_ROWS));
}

void OledDisplay::draw_text(uint8_t col, uint8_t page, const char *text, uint8_t scale)
{
    if (0 == scale) {
        return;
    }
    uint32_t x = (uint32_t)col * OLED_DISPLAY_CHAR_WIDTH * scale;
    const uint32_t y0 = (uint32_t)page * OLED_DISPLAY_PAGE_ROWS;
    for (const char *c = text; ('\0' != *c) && (x < OLED_DISPLAY_WIDTH); c++) {
        uint8_t ch = (uint8_t)*c;
        if ((ch < FONT5X7_FIRST_CHAR) || (ch > FONT5X7_LAST_CHAR)) {
            ch = '?';
        }
        const uint8_t *glyph = font5x7[ch - FONT5X7_FIRST_CHAR];
        // Each font pixel becomes a scale x scale square.
        for (uint32_t gx = 0; gx < FONT5X7_WIDTH * scale; gx++) {
            const uint8_t column = glyph[gx / scale];
            for (uint32_t gy = 0; gy < FONT5X7_HEIGHT * scale; gy++) {
                if (0 != (column & (1u << (gy / scale)))) {
                    set_pixel(x + gx, y0 + gy);
                }
            }
        }
        x += OLED_DISPLAY_CHAR_WIDTH * scale;
    }
}

void OledDisplay::draw_bar(uint8_t page, uint8_t percent)
{
    if (percent > OLED_DISPLAY_PERCENT_MAX) {
        percent = OLED_DISPLAY_PERCENT_MAX;
    }
    const uint32_t top = (uint32_t)page * OLED_DISPLAY_PAGE_ROWS;
    const uint32_t bottom = top + OLED_DISPLAY_PAGE_ROWS - 1;
    const uint32_t right = OLED_DISPLAY_WIDTH - 1;
    // Outline, then the fill inside it with a one-pixel gap.
    for (uint32_t x = 0; x <= right; x++) {
        set_pixel(x, top);
        set_pixel(x, bottom);
    }
    for (uint32_t y = top; y <= bottom; y++) {
        set_pixel(0, y);
        set_pixel(right, y);
    }
    const uint32_t fill_width = (OLED_DISPLAY_WIDTH - 2 * OLED_DISPLAY_BAR_INSET) * percent / OLED_DISPLAY_PERCENT_MAX;
    for (uint32_t x = OLED_DISPLAY_BAR_INSET; x < OLED_DISPLAY_BAR_INSET + fill_width; x++) {
        for (uint32_t y = top + OLED_DISPLAY_BAR_INSET; y <= bottom - OLED_DISPLAY_BAR_INSET; y++) {
            set_pixel(x, y);
        }
    }
}

esp_err_t OledDisplay::flush()
{
    if (nullptr == panel_) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_lcd_panel_draw_bitmap(panel_, 0, 0, OLED_DISPLAY_WIDTH, OLED_DISPLAY_HEIGHT, buf_);
}
