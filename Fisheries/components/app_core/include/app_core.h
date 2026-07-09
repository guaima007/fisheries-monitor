#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define APP_EVENT_LOG_CAPACITY 32

typedef enum {
    APP_WATER_LEVEL_UNKNOWN = 0,
    APP_WATER_LEVEL_NORMAL,
    APP_WATER_LEVEL_LOW,
} app_water_level_t;

typedef enum {
    CONTROL_SOURCE_LOCAL = 0,
    CONTROL_SOURCE_UI,
    CONTROL_SOURCE_HTTP,
    CONTROL_SOURCE_AGENT,
} control_source_t;

typedef enum {
    APP_EVENT_INFO = 0,
    APP_EVENT_WARNING,
    APP_EVENT_ALARM,
    APP_EVENT_AGENT,
} app_event_type_t;

typedef struct {
    gpio_num_t relay_air_gpio;
    gpio_num_t relay_water_gpio;
    int relay_active_level;
} app_core_hw_config_t;

typedef struct {
    float dissolved_oxygen_start_mg_l;
    float dissolved_oxygen_stop_mg_l;
    int32_t dissolved_oxygen_confirm_ms;
    float water_low_mv;
    float water_normal_mv;
    float temp_low_c;
    float temp_high_c;
    int32_t air_max_run_ms;
    int32_t water_max_run_ms;
    int32_t clog_detect_ms;
} app_config_t;

typedef struct {
    bool temperature_valid;
    float temperature_c;
    bool ads_ok;
    float ads_a0_mv;
    float ads_a1_mv;
    float dissolved_oxygen_mg_l;
    app_water_level_t water_level;
    bool air_on;
    bool water_on;
    bool auto_mode;
    int64_t air_started_ms;
    int64_t water_started_ms;
    bool temp_low_alarm;
    bool temp_high_alarm;
    bool low_oxygen_alarm;
    bool touch_online;
    bool wifi_connected;
    bool mqtt_connected;
    char ip_addr[16];
    int wifi_rssi;
    int64_t agent_last_seen_ms;
    uint32_t free_heap;
    uint32_t free_psram;
    int64_t uptime_ms;
} app_state_snapshot_t;

typedef struct {
    uint32_t id;
    int64_t timestamp_ms;
    app_event_type_t type;
    control_source_t source;
    char message[128];
} app_event_log_entry_t;

esp_err_t app_core_init(const app_core_hw_config_t *hw_config);
void app_core_start_control_task(void);

void app_state_get_snapshot(app_state_snapshot_t *out);
void app_core_update_temperature(bool valid, float temperature_c);
void app_core_update_ads(bool ok, float a0_mv);
void app_core_update_water_level(bool low);
void app_core_set_touch_online(bool online);
void app_core_set_wifi_status(bool connected, const char *ip_addr, int rssi);
void app_core_set_mqtt_status(bool connected);
void app_core_note_agent_seen(void);

void app_config_get(app_config_t *out);
esp_err_t app_config_set(const app_config_t *cfg);

esp_err_t control_request_air(bool on, control_source_t source, char *reason, size_t reason_len);
esp_err_t control_request_water(bool on, control_source_t source, char *reason, size_t reason_len);
esp_err_t control_set_mode(bool auto_mode, control_source_t source);

void app_event_log_append(app_event_type_t type, control_source_t source, const char *message);
size_t app_event_log_get_recent(app_event_log_entry_t *out, size_t max_entries);

const char *app_water_level_to_str(app_water_level_t level);
const char *control_source_to_str(control_source_t source);
const char *app_event_type_to_str(app_event_type_t type);

#ifdef __cplusplus
}
#endif
