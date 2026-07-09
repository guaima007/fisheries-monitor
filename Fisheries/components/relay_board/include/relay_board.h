#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_err.h"

typedef enum {
    RELAY_BOARD_AIR = 0,
    RELAY_BOARD_WATER,
} relay_board_channel_t;

typedef struct {
    gpio_num_t air_gpio;
    gpio_num_t water_gpio;
    int active_level;            // 0 = low triggers relay, 1 = high triggers relay
} relay_board_config_t;

esp_err_t relay_board_init(const relay_board_config_t *config);
esp_err_t relay_board_set(relay_board_channel_t channel, bool on);
