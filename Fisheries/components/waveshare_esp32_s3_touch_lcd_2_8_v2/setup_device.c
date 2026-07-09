/*
 * Board-specific LCD and touch factory functions for
 * Waveshare ESP32-S3 Touch LCD 2.8 V2.
 */

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_touch_cst3530.h"

static const char *TAG = "WS_ESP32S3_2_8_SETUP";

esp_err_t lcd_panel_factory_entry_t(esp_lcd_panel_io_handle_t io,
                                    const esp_lcd_panel_dev_config_t *panel_dev_config,
                                    esp_lcd_panel_handle_t *ret_panel)
{
    esp_lcd_panel_dev_config_t panel_dev_cfg = {0};
    memcpy(&panel_dev_cfg, panel_dev_config, sizeof(esp_lcd_panel_dev_config_t));

    esp_err_t ret = esp_lcd_new_panel_st7789(io, &panel_dev_cfg, ret_panel);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create ST7789 panel: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "Created ST7789 panel");
    return ESP_OK;
}

esp_err_t lcd_touch_factory_entry_t(esp_lcd_panel_io_handle_t io,
                                    const esp_lcd_touch_config_t *touch_dev_config,
                                    esp_lcd_touch_handle_t *ret_touch)
{
    esp_lcd_touch_config_t touch_cfg = {0};
    memcpy(&touch_cfg, touch_dev_config, sizeof(esp_lcd_touch_config_t));

    if (touch_cfg.int_gpio_num != GPIO_NUM_NC) {
        touch_cfg.interrupt_callback = NULL;
    }

    esp_err_t ret = esp_lcd_touch_new_i2c_cst3530(io, &touch_cfg, ret_touch);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create CST3530 touch driver: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "Created CST3530 touch driver");
    return ESP_OK;
}
