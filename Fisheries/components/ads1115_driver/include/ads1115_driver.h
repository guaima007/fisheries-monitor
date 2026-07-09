#pragma once

#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_err.h"

typedef struct {
    i2c_port_num_t i2c_port;
    gpio_num_t sda_io_num;
    gpio_num_t scl_io_num;
    uint8_t address;
    uint32_t scl_speed_hz;
} ads1115_driver_config_t;

esp_err_t ads1115_driver_init(const ads1115_driver_config_t *config);
esp_err_t ads1115_driver_read_mv(uint8_t channel, float *mv);
esp_err_t ads1115_driver_read_average_mv(uint8_t channel, int sample_count, float *mv);
