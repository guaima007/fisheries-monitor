#include "ds18b20_sensor.h"

#include "ds18b20.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "onewire_bus.h"

static const char *TAG = "ds18b20_sensor";

static gpio_num_t s_gpio = GPIO_NUM_NC;
static onewire_bus_handle_t s_bus;
static ds18b20_device_handle_t s_device;

static esp_err_t find_sensor(void)
{
    onewire_device_iter_handle_t iter = NULL;
    ESP_RETURN_ON_ERROR(onewire_new_device_iter(s_bus, &iter), TAG, "iterator failed");

    onewire_device_t device;
    esp_err_t result = ESP_ERR_NOT_FOUND;
    while (onewire_device_iter_get_next(iter, &device) == ESP_OK) {
        ds18b20_config_t ds_config = {};
        if (ds18b20_new_device_from_enumeration(&device, &ds_config, &s_device) == ESP_OK) {
            onewire_device_address_t address;
            ds18b20_get_device_address(s_device, &address);
            ESP_LOGI(TAG, "found sensor, address=%016llX", address);
            ESP_RETURN_ON_ERROR(ds18b20_set_resolution(s_device, DS18B20_RESOLUTION_12B), TAG, "set resolution failed");
            result = ESP_OK;
            break;
        }
    }

    ESP_ERROR_CHECK_WITHOUT_ABORT(onewire_del_device_iter(iter));
    return result;
}

esp_err_t ds18b20_sensor_init(gpio_num_t gpio_num)
{
    s_gpio = gpio_num;

    onewire_bus_config_t bus_config = {
        .bus_gpio_num = s_gpio,
        .flags.en_pull_up = true,
    };
    onewire_bus_rmt_config_t rmt_config = {
        .max_rx_bytes = 10,
    };
    ESP_RETURN_ON_ERROR(onewire_new_bus_rmt(&bus_config, &rmt_config, &s_bus), TAG, "1-wire bus init failed");
    ESP_LOGI(TAG, "1-Wire bus initialized on GPIO%d", s_gpio);

    return find_sensor();
}

esp_err_t ds18b20_sensor_read_c(float *temperature_c)
{
    ESP_RETURN_ON_FALSE(temperature_c != NULL, ESP_ERR_INVALID_ARG, TAG, "temperature is null");
    ESP_RETURN_ON_FALSE(s_bus != NULL, ESP_ERR_INVALID_STATE, TAG, "sensor not initialized");

    if (s_device == NULL) {
        ESP_RETURN_ON_ERROR(find_sensor(), TAG, "sensor not found");
    }

    ESP_RETURN_ON_ERROR(ds18b20_trigger_temperature_conversion_for_all(s_bus), TAG, "conversion failed");
    vTaskDelay(pdMS_TO_TICKS(800));
    return ds18b20_get_temperature(s_device, temperature_c);
}
