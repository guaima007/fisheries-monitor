#pragma once

#include "driver/gpio.h"
#include "esp_err.h"

esp_err_t ds18b20_sensor_init(gpio_num_t gpio_num);
esp_err_t ds18b20_sensor_read_c(float *temperature_c);
