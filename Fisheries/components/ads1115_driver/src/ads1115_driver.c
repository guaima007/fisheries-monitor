#include "ads1115_driver.h"

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ads1115";

#define ADS1115_TIMEOUT_MS 100
#define ADS1115_CONVERSION_DELAY_MS 12
#define ADS1115_FULL_SCALE_MV 4096.0f

static i2c_master_dev_handle_t s_ads1115;
static i2c_master_bus_handle_t s_bus;

esp_err_t ads1115_driver_init(const ads1115_driver_config_t *config)
{
    ESP_RETURN_ON_FALSE(config != NULL, ESP_ERR_INVALID_ARG, TAG, "config is null");

    i2c_master_bus_config_t bus_config = {
        .i2c_port = config->i2c_port,
        .sda_io_num = config->sda_io_num,
        .scl_io_num = config->scl_io_num,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &s_bus), TAG, "i2c bus init failed");

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = config->address,
        .scl_speed_hz = config->scl_speed_hz,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_bus, &dev_config, &s_ads1115), TAG, "add device failed");

    ESP_LOGI(TAG, "initialized at address 0x%02x, SCL=%d, SDA=%d", config->address, config->scl_io_num, config->sda_io_num);
    return ESP_OK;
}

esp_err_t ads1115_driver_read_mv(uint8_t channel, float *mv)
{
    ESP_RETURN_ON_FALSE(channel <= 3, ESP_ERR_INVALID_ARG, TAG, "invalid channel");
    ESP_RETURN_ON_FALSE(mv != NULL, ESP_ERR_INVALID_ARG, TAG, "mv is null");
    ESP_RETURN_ON_FALSE(s_ads1115 != NULL, ESP_ERR_INVALID_STATE, TAG, "driver not initialized");

    const uint16_t mux = (uint16_t)(0x4000 + ((uint16_t)channel << 12));
    const uint16_t config = 0x8000 | mux | 0x0200 | 0x0100 | 0x0080 | 0x0003;
    uint8_t write_config[] = {
        0x01,
        (uint8_t)(config >> 8),
        (uint8_t)(config & 0xff),
    };

    ESP_RETURN_ON_ERROR(i2c_master_transmit(s_ads1115, write_config, sizeof(write_config), ADS1115_TIMEOUT_MS), TAG, "write config failed");
    vTaskDelay(pdMS_TO_TICKS(ADS1115_CONVERSION_DELAY_MS));

    uint8_t pointer = 0x00;
    uint8_t raw_bytes[2] = {0};
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(s_ads1115, &pointer, 1, raw_bytes, sizeof(raw_bytes), ADS1115_TIMEOUT_MS),
                        TAG,
                        "read conversion failed");

    const int16_t raw = (int16_t)((raw_bytes[0] << 8) | raw_bytes[1]);
    float result = ((float)raw * ADS1115_FULL_SCALE_MV) / 32768.0f;
    if (result < 0.0f) {
        result = 0.0f;
    }

    *mv = result;
    return ESP_OK;
}

esp_err_t ads1115_driver_read_average_mv(uint8_t channel, int sample_count, float *mv)
{
    ESP_RETURN_ON_FALSE(sample_count > 0, ESP_ERR_INVALID_ARG, TAG, "invalid sample count");
    ESP_RETURN_ON_FALSE(mv != NULL, ESP_ERR_INVALID_ARG, TAG, "mv is null");

    float total = 0.0f;
    for (int i = 0; i < sample_count; i++) {
        float sample_mv = 0.0f;
        ESP_RETURN_ON_ERROR(ads1115_driver_read_mv(channel, &sample_mv), TAG, "sample failed");
        total += sample_mv;
    }

    *mv = total / sample_count;
    return ESP_OK;
}
