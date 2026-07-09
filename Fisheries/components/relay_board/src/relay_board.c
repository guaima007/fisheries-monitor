#include "relay_board.h"

#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "relay_board";

static gpio_num_t s_air_gpio = GPIO_NUM_NC;
static gpio_num_t s_water_gpio = GPIO_NUM_NC;
static int s_active_level = 1;

static gpio_num_t channel_to_gpio(relay_board_channel_t channel)
{
    switch (channel) {
    case RELAY_BOARD_AIR:
        return s_air_gpio;
    case RELAY_BOARD_WATER:
        return s_water_gpio;
    default:
        return GPIO_NUM_NC;
    }
}

esp_err_t relay_board_init(const relay_board_config_t *config)
{
    ESP_RETURN_ON_FALSE(config != NULL, ESP_ERR_INVALID_ARG, TAG, "config is null");
    ESP_RETURN_ON_FALSE(config->active_level == 0 || config->active_level == 1,
                        ESP_ERR_INVALID_ARG, TAG, "invalid active level");

    s_air_gpio = config->air_gpio;
    s_water_gpio = config->water_gpio;
    s_active_level = config->active_level;

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << s_air_gpio) | (1ULL << s_water_gpio),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io_conf), TAG, "gpio config failed");

    // Power-on default: both relays off
    const int inactive = 1 - s_active_level;
    gpio_set_level(s_air_gpio, inactive);
    gpio_set_level(s_water_gpio, inactive);

    ESP_LOGI(TAG,
             "initialized air_gpio=%d water_gpio=%d active_level=%d",
             s_air_gpio, s_water_gpio, s_active_level);
    return ESP_OK;
}

esp_err_t relay_board_set(relay_board_channel_t channel, bool on)
{
    const gpio_num_t gpio = channel_to_gpio(channel);
    if (gpio == GPIO_NUM_NC) {
        return ESP_ERR_INVALID_ARG;
    }

    const int level = on ? s_active_level : (1 - s_active_level);
    return gpio_set_level(gpio, level);
}
