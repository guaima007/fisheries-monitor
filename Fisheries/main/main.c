#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ads1115_driver.h"
#include "agent_bridge.h"
#include "app_core.h"
#include "display_port.h"
#include "driver/gpio.h"
#include "ds18b20_sensor.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_bridge.h"
#include "nvs_flash.h"
#include "ui.h"
#include "voice_player.h"

static const char *TAG = "fisheries";

#define PIN_DS18B20 GPIO_NUM_44
#define PIN_I2C_SCL GPIO_NUM_10
#define PIN_I2C_SDA GPIO_NUM_11
#define PIN_RELAY_AIR GPIO_NUM_15
#define PIN_RELAY_WATER GPIO_NUM_18
#define PIN_WATER_FLOAT GPIO_NUM_43

#define RELAY_ACTIVE_LEVEL 0
#define ADS1115_ADDR 0x48
#define ADS1115_SAMPLE_COUNT 8

static void print_console_banner(void)
{
    printf("\n");
    printf("+----------------------------------------------------------------------------+\n");
    printf("| 9th AI for Design & Design for AI!                                         |\n");
    printf("| Fisheries Smart RAS Monitor - Main Controller                              |\n");
    printf("| ESP32-S3 + LVGL + MQTT + Safety Relay Arbitration                           |\n");
    printf("+----------------------------------------------------------------------------+\n\n");
}

static void trim_line(char *line)
{
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || isspace((unsigned char)line[len - 1]))) {
        line[--len] = '\0';
    }

    char *start = line;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }
    if (start != line) {
        memmove(line, start, strlen(start) + 1);
    }
}

static void str_to_lower(char *text)
{
    for (; *text != '\0'; text++) {
        *text = (char)tolower((unsigned char)*text);
    }
}

static void print_status(void)
{
    app_state_snapshot_t state;
    app_state_get_snapshot(&state);

    printf("\n");
    printf("+----------------------- Fisheries Controller Status ------------------------+\n");
    printf("| %-18s | %-51s |\n", "Temperature",
           state.temperature_valid ? "valid" : "invalid");
    printf("| %-18s | %7.2f C%42s |\n", "Temp value", state.temperature_c, "");
    printf("| %-18s | %-51s |\n", "ADS1115", state.ads_ok ? "ok" : "fail");
    printf("| %-18s | %7.1f mV%41s |\n", "Dissolved O2 A0", state.ads_a0_mv, "");
    printf("| %-18s | %7.2f mg/L%38s |\n", "DO estimate", state.dissolved_oxygen_mg_l, "");
    printf("| %-18s | %-51s |\n", "Water level", app_water_level_to_str(state.water_level));
    printf("| %-18s | air=%-5s water=%-5s mode=%-8s%19s |\n", "Control",
           state.air_on ? "on" : "off",
           state.water_on ? "on" : "off",
           state.auto_mode ? "auto" : "manual", "");
    printf("| %-18s | %-8s %-42s |\n", "WiFi",
           state.wifi_connected ? "online" : "offline", state.ip_addr);
    printf("+----------------------------------------------------------------------------+\n\n");
}

static void print_help(void)
{
    printf("\n");
    printf("+-------------------------- Serial Console Commands -------------------------+\n");
    printf("| %-14s | %-55s |\n", "status", "print current controller state");
    printf("| %-14s | %-55s |\n", "auto on", "enable automatic oxygen control");
    printf("| %-14s | %-55s |\n", "auto off", "disable automatic oxygen control");
    printf("| %-14s | %-55s |\n", "air on/off", "manual air pump control");
    printf("| %-14s | %-55s |\n", "water on/off", "manual water pump control; low water blocks ON");
    printf("| %-14s | %-55s |\n", "voice test", "play /sdcard/voice/ai_done.mp3");
    printf("| %-14s | %-55s |\n", "help", "show this command table");
    printf("+----------------------------------------------------------------------------+\n\n");
}

static void command_task(void *arg)
{
    (void)arg;
    char line[64];
    char reason[64];

    print_help();
    while (fgets(line, sizeof(line), stdin) != NULL) {
        trim_line(line);
        str_to_lower(line);

        if (strcmp(line, "help") == 0) {
            print_help();
        } else if (strcmp(line, "status") == 0) {
            print_status();
        } else if (strcmp(line, "auto on") == 0) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(control_set_mode(true, CONTROL_SOURCE_LOCAL));
        } else if (strcmp(line, "auto off") == 0) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(control_set_mode(false, CONTROL_SOURCE_LOCAL));
        } else if (strcmp(line, "air on") == 0) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(control_request_air(true, CONTROL_SOURCE_LOCAL, reason, sizeof(reason)));
        } else if (strcmp(line, "air off") == 0) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(control_request_air(false, CONTROL_SOURCE_LOCAL, reason, sizeof(reason)));
        } else if (strcmp(line, "water on") == 0) {
            esp_err_t err = control_request_water(true, CONTROL_SOURCE_LOCAL, reason, sizeof(reason));
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "water command refused: %s", reason);
            }
        } else if (strcmp(line, "water off") == 0) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(control_request_water(false, CONTROL_SOURCE_LOCAL, reason, sizeof(reason)));
        } else if (strcmp(line, "voice test") == 0) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_play(VOICE_PROMPT_AI_DONE));
        } else if (line[0] != '\0') {
            ESP_LOGW(TAG, "unknown command: %s", line);
            print_help();
        }
    }

    vTaskDelete(NULL);
}

static void temp_task(void *arg)
{
    (void)arg;

    while (1) {
        float temperature_c = 0.0f;
        esp_err_t err = ds18b20_sensor_read_c(&temperature_c);
        bool valid = err == ESP_OK && temperature_c != -127.0f && temperature_c != 85.0f;
        if (!valid) {
            ESP_LOGW(TAG, "invalid DS18B20 temperature: err=%s, value=%.2fC", esp_err_to_name(err), temperature_c);
        }
        app_core_update_temperature(valid, valid ? temperature_c : 0.0f);
        vTaskDelay(pdMS_TO_TICKS(valid ? 1000 : 3000));
    }
}

static void ads_task(void *arg)
{
    (void)arg;

    while (1) {
        float a0_mv = 0.0f;
        esp_err_t err = ads1115_driver_read_average_mv(0, ADS1115_SAMPLE_COUNT, &a0_mv);

        if (err == ESP_OK) {
            app_core_update_ads(true, a0_mv);
        } else {
            ESP_LOGW(TAG, "ADS1115 read failed: %s", esp_err_to_name(err));
            app_core_update_ads(false, 0.0f);
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static void water_float_task(void *arg)
{
    (void)arg;

    gpio_config_t io_conf = {
        .pin_bit_mask = 1ULL << PIN_WATER_FLOAT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    while (1) {
        // float switch: closed → 0 (LOW water), open → 1 (NORMAL)
        bool low = gpio_get_level(PIN_WATER_FLOAT) == 0;
        app_core_update_water_level(low);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

static esp_err_t init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

void app_main(void)
{
    setvbuf(stdin, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);

    print_console_banner();

    ESP_ERROR_CHECK(init_nvs());

    ads1115_driver_config_t ads_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .address = ADS1115_ADDR,
        .scl_speed_hz = 100000,
    };
    ESP_ERROR_CHECK(ads1115_driver_init(&ads_config));

    app_core_hw_config_t hw_config = {
        .relay_air_gpio = PIN_RELAY_AIR,
        .relay_water_gpio = PIN_RELAY_WATER,
        .relay_active_level = RELAY_ACTIVE_LEVEL,
    };
    ESP_ERROR_CHECK(app_core_init(&hw_config));

    ESP_ERROR_CHECK_WITHOUT_ABORT(ds18b20_sensor_init(PIN_DS18B20));

    ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_init());
    ESP_ERROR_CHECK_WITHOUT_ABORT(display_port_init());
    ESP_ERROR_CHECK_WITHOUT_ABORT(ui_start());
    ESP_ERROR_CHECK_WITHOUT_ABORT(agent_bridge_start());
    ESP_ERROR_CHECK_WITHOUT_ABORT(mqtt_bridge_start());

    app_core_start_control_task();
    xTaskCreate(temp_task, "temp_task", 4096, NULL, 5, NULL);
    xTaskCreate(ads_task, "ads_task", 4096, NULL, 5, NULL);
    xTaskCreate(water_float_task, "water_float", 2048, NULL, 4, NULL);
    xTaskCreate(command_task, "command_task", 4096, NULL, 4, NULL);

    app_event_log_append(APP_EVENT_INFO, CONTROL_SOURCE_LOCAL, "application started");
}
