#include "app_core.h"

#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "relay_board.h"

static const char *TAG = "app_core";
static const char *NVS_NS = "fish_cfg";

static app_state_snapshot_t s_state = {
    .water_level = APP_WATER_LEVEL_UNKNOWN,
    .auto_mode = true,
};
static app_config_t s_config = {
    .dissolved_oxygen_start_mg_l = 4.0f,
    .dissolved_oxygen_stop_mg_l = 5.5f,
    .dissolved_oxygen_confirm_ms = 5000,
    .water_low_mv = 1000.0f,
    .water_normal_mv = 2000.0f,
    .temp_low_c = 18.0f,
    .temp_high_c = 30.0f,
    .air_max_run_ms = 120000,
    .water_max_run_ms = 300000,
    .clog_detect_ms = 30000,
};
static SemaphoreHandle_t s_lock;
static app_event_log_entry_t s_events[APP_EVENT_LOG_CAPACITY];
static uint32_t s_event_next_id = 1;
static size_t s_event_count;
static size_t s_event_write_index;
static bool s_control_task_started;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void copy_reason(char *reason, size_t reason_len, const char *text)
{
    if (reason != NULL && reason_len > 0) {
        snprintf(reason, reason_len, "%s", text);
    }
}

const char *app_water_level_to_str(app_water_level_t level)
{
    switch (level) {
    case APP_WATER_LEVEL_NORMAL:
        return "normal";
    case APP_WATER_LEVEL_LOW:
        return "low";
    default:
        return "unknown";
    }
}

const char *control_source_to_str(control_source_t source)
{
    switch (source) {
    case CONTROL_SOURCE_UI:
        return "ui";
    case CONTROL_SOURCE_HTTP:
        return "http";
    case CONTROL_SOURCE_AGENT:
        return "agent";
    default:
        return "local";
    }
}

const char *app_event_type_to_str(app_event_type_t type)
{
    switch (type) {
    case APP_EVENT_WARNING:
        return "warning";
    case APP_EVENT_ALARM:
        return "alarm";
    case APP_EVENT_AGENT:
        return "agent";
    default:
        return "info";
    }
}

void app_event_log_append(app_event_type_t type, control_source_t source, const char *message)
{
    if (s_lock == NULL || message == NULL) {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    app_event_log_entry_t *entry = &s_events[s_event_write_index];
    entry->id = s_event_next_id++;
    entry->timestamp_ms = now_ms();
    entry->type = type;
    entry->source = source;
    snprintf(entry->message, sizeof(entry->message), "%s", message);
    s_event_write_index = (s_event_write_index + 1) % APP_EVENT_LOG_CAPACITY;
    if (s_event_count < APP_EVENT_LOG_CAPACITY) {
        s_event_count++;
    }
    xSemaphoreGive(s_lock);

    ESP_LOGI(TAG, "event[%s/%s]: %s", app_event_type_to_str(type), control_source_to_str(source), message);
}

size_t app_event_log_get_recent(app_event_log_entry_t *out, size_t max_entries)
{
    if (out == NULL || max_entries == 0 || s_lock == NULL) {
        return 0;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    const size_t count = s_event_count < max_entries ? s_event_count : max_entries;
    const size_t oldest = (s_event_write_index + APP_EVENT_LOG_CAPACITY - s_event_count) % APP_EVENT_LOG_CAPACITY;
    for (size_t i = 0; i < count; i++) {
        size_t src = (oldest + s_event_count - count + i) % APP_EVENT_LOG_CAPACITY;
        out[i] = s_events[src];
    }
    xSemaphoreGive(s_lock);
    return count;
}

static esp_err_t load_config_from_nvs(void)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(err, TAG, "open nvs failed");

    size_t size = sizeof(s_config);
    err = nvs_get_blob(nvs, "config", &s_config, &size);
    nvs_close(nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    ESP_RETURN_ON_FALSE(size == sizeof(s_config), ESP_ERR_INVALID_SIZE, TAG, "bad config size");
    return err;
}

static esp_err_t save_config_to_nvs(const app_config_t *cfg)
{
    nvs_handle_t nvs;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NS, NVS_READWRITE, &nvs), TAG, "open nvs failed");
    esp_err_t err = nvs_set_blob(nvs, "config", cfg, sizeof(*cfg));
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

esp_err_t app_core_init(const app_core_hw_config_t *hw_config)
{
    ESP_RETURN_ON_FALSE(hw_config != NULL, ESP_ERR_INVALID_ARG, TAG, "hw config is null");

    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG, "state lock failed");

    relay_board_config_t relay_config = {
        .air_gpio = hw_config->relay_air_gpio,
        .water_gpio = hw_config->relay_water_gpio,
        .active_level = hw_config->relay_active_level,
    };
    ESP_RETURN_ON_ERROR(relay_board_init(&relay_config), TAG, "relay init failed");
    ESP_RETURN_ON_ERROR(load_config_from_nvs(), TAG, "config load failed");

    app_event_log_append(APP_EVENT_INFO, CONTROL_SOURCE_LOCAL, "system initialized");
    return ESP_OK;
}

void app_config_get(app_config_t *out)
{
    if (out == NULL || s_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_config;
    xSemaphoreGive(s_lock);
}

esp_err_t app_config_set(const app_config_t *cfg)
{
    ESP_RETURN_ON_FALSE(cfg != NULL, ESP_ERR_INVALID_ARG, TAG, "config is null");
    ESP_RETURN_ON_FALSE(cfg->dissolved_oxygen_start_mg_l >= 0.0f &&
                            cfg->dissolved_oxygen_stop_mg_l > cfg->dissolved_oxygen_start_mg_l &&
                            cfg->water_low_mv >= 0.0f &&
                            cfg->water_normal_mv > cfg->water_low_mv &&
                            cfg->air_max_run_ms > 0 &&
                            cfg->water_max_run_ms > 0,
                        ESP_ERR_INVALID_ARG,
                        TAG,
                        "invalid config");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_config = *cfg;
    xSemaphoreGive(s_lock);

    ESP_RETURN_ON_ERROR(save_config_to_nvs(cfg), TAG, "config save failed");
    app_event_log_append(APP_EVENT_INFO, CONTROL_SOURCE_UI, "configuration updated");
    return ESP_OK;
}

void app_state_get_snapshot(app_state_snapshot_t *out)
{
    if (out == NULL || s_lock == NULL) {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_state;
    xSemaphoreGive(s_lock);

    out->uptime_ms = now_ms();
    out->free_heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    out->free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
}

void app_core_update_temperature(bool valid, float temperature_c)
{
    bool state_changed = false;
    bool low_changed = false;
    bool high_changed = false;
    bool low_alarm = false;
    bool high_alarm = false;
    app_config_t cfg;
    app_config_get(&cfg);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    state_changed = s_state.temperature_valid != valid;
    s_state.temperature_valid = valid;
    if (valid) {
        s_state.temperature_c = temperature_c;
        low_alarm = temperature_c < cfg.temp_low_c;
        high_alarm = temperature_c > cfg.temp_high_c;
        low_changed = s_state.temp_low_alarm != low_alarm;
        high_changed = s_state.temp_high_alarm != high_alarm;
        s_state.temp_low_alarm = low_alarm;
        s_state.temp_high_alarm = high_alarm;
    } else {
        s_state.temp_low_alarm = false;
        s_state.temp_high_alarm = false;
    }
    xSemaphoreGive(s_lock);

    if (state_changed) {
        app_event_log_append(valid ? APP_EVENT_INFO : APP_EVENT_WARNING,
                             CONTROL_SOURCE_LOCAL,
                             valid ? "temperature sensor online" : "temperature sensor invalid");
    }
    if (low_changed) {
        app_event_log_append(low_alarm ? APP_EVENT_ALARM : APP_EVENT_INFO,
                             CONTROL_SOURCE_LOCAL,
                             low_alarm ? "low temperature alarm" : "low temperature recovered");
    }
    if (high_changed) {
        app_event_log_append(high_alarm ? APP_EVENT_ALARM : APP_EVENT_INFO,
                             CONTROL_SOURCE_LOCAL,
                             high_alarm ? "high temperature alarm" : "high temperature recovered");
    }
}

void app_core_update_ads(bool ok, float a0_mv)
{
    bool ads_changed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ads_changed = s_state.ads_ok != ok;
    s_state.ads_ok = ok;
    if (ok) {
        s_state.ads_a0_mv = a0_mv;
        s_state.dissolved_oxygen_mg_l = (a0_mv / 3300.0f) * 20.0f;
    } else {
        s_state.water_level = APP_WATER_LEVEL_UNKNOWN;
    }
    xSemaphoreGive(s_lock);

    if (ads_changed) {
        app_event_log_append(ok ? APP_EVENT_INFO : APP_EVENT_WARNING,
                             CONTROL_SOURCE_LOCAL,
                             ok ? "ADS1115 online" : "ADS1115 read failed");
    }
}

void app_core_update_water_level(bool low)
{
    bool water_changed = false;
    bool force_water_off = false;
    app_water_level_t new_level = low ? APP_WATER_LEVEL_LOW : APP_WATER_LEVEL_NORMAL;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state.ads_a1_mv = low ? 0.0f : 3300.0f;  // emulate old A2 voltage for UI/MQTT
    water_changed = s_state.water_level != new_level;
    s_state.water_level = new_level;
    force_water_off = s_state.water_level == APP_WATER_LEVEL_LOW && s_state.water_on;
    xSemaphoreGive(s_lock);

    if (water_changed) {
        char msg[64];
        snprintf(msg, sizeof(msg), "water level %s", app_water_level_to_str(new_level));
        app_event_log_append(new_level == APP_WATER_LEVEL_LOW ? APP_EVENT_ALARM : APP_EVENT_INFO,
                             CONTROL_SOURCE_LOCAL, msg);
    }
    if (force_water_off) {
        char reason[64];
        control_request_water(false, CONTROL_SOURCE_LOCAL, reason, sizeof(reason));
    }
}

void app_core_set_touch_online(bool online)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state.touch_online = online;
    xSemaphoreGive(s_lock);
}

void app_core_set_wifi_status(bool connected, const char *ip_addr, int rssi)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state.wifi_connected = connected;
    s_state.wifi_rssi = rssi;
    snprintf(s_state.ip_addr, sizeof(s_state.ip_addr), "%s", ip_addr != NULL ? ip_addr : "");
    xSemaphoreGive(s_lock);
}

void app_core_set_mqtt_status(bool connected)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state.mqtt_connected = connected;
    xSemaphoreGive(s_lock);
}

void app_core_note_agent_seen(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state.agent_last_seen_ms = now_ms();
    xSemaphoreGive(s_lock);
}

static void set_low_oxygen_alarm(bool alarm)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state.low_oxygen_alarm = alarm;
    xSemaphoreGive(s_lock);
}

esp_err_t control_request_air(bool on, control_source_t source, char *reason, size_t reason_len)
{
    bool changed = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_state.air_on != on) {
        s_state.air_on = on;
        s_state.air_started_ms = on ? now_ms() : 0;
        changed = true;
    }
    xSemaphoreGive(s_lock);

    if (changed) {
        ESP_RETURN_ON_ERROR(relay_board_set(RELAY_BOARD_AIR, on), TAG, "air relay failed");
        app_event_log_append(APP_EVENT_INFO, source, on ? "air pump on" : "air pump off");
    }
    copy_reason(reason, reason_len, "ok");
    return ESP_OK;
}

esp_err_t control_request_water(bool on, control_source_t source, char *reason, size_t reason_len)
{
    bool changed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (on && s_state.water_level == APP_WATER_LEVEL_LOW) {
        xSemaphoreGive(s_lock);
        copy_reason(reason, reason_len, "low water protection");
        app_event_log_append(APP_EVENT_WARNING, source, "water pump refused: low water protection");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_state.water_on != on) {
        s_state.water_on = on;
        s_state.water_started_ms = on ? now_ms() : 0;
        changed = true;
    }
    xSemaphoreGive(s_lock);

    if (changed) {
        ESP_RETURN_ON_ERROR(relay_board_set(RELAY_BOARD_WATER, on), TAG, "water relay failed");
        app_event_log_append(APP_EVENT_INFO, source, on ? "water pump on" : "water pump off");
    }
    copy_reason(reason, reason_len, "ok");
    return ESP_OK;
}

esp_err_t control_set_mode(bool auto_mode, control_source_t source)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state.auto_mode = auto_mode;
    xSemaphoreGive(s_lock);
    app_event_log_append(APP_EVENT_INFO, source, auto_mode ? "automatic mode enabled" : "manual mode enabled");
    return ESP_OK;
}

static void control_task(void *arg)
{
    (void)arg;
    int64_t low_oxygen_since_ms = 0;
    int64_t oxygen_recovered_since_ms = 0;

    while (1) {
        app_state_snapshot_t state;
        app_config_t cfg;
        app_state_get_snapshot(&state);
        app_config_get(&cfg);

        const int64_t now = now_ms();
        if (state.water_level == APP_WATER_LEVEL_LOW && state.water_on) {
            char reason[64];
            control_request_water(false, CONTROL_SOURCE_LOCAL, reason, sizeof(reason));
        }
        if (state.air_on && state.air_started_ms > 0 && now - state.air_started_ms >= cfg.air_max_run_ms) {
            char reason[64];
            control_request_air(false, CONTROL_SOURCE_LOCAL, reason, sizeof(reason));
            app_event_log_append(APP_EVENT_WARNING, CONTROL_SOURCE_LOCAL, "air pump timeout");
        }
        if (state.water_on && state.water_started_ms > 0 && now - state.water_started_ms >= cfg.water_max_run_ms) {
            char reason[64];
            control_request_water(false, CONTROL_SOURCE_LOCAL, reason, sizeof(reason));
            app_event_log_append(APP_EVENT_WARNING, CONTROL_SOURCE_LOCAL, "water pump timeout");
        }

        if (state.auto_mode && state.ads_ok) {
            if (state.dissolved_oxygen_mg_l < cfg.dissolved_oxygen_start_mg_l) {
                if (low_oxygen_since_ms == 0) {
                    low_oxygen_since_ms = now;
                    set_low_oxygen_alarm(true);
                    app_event_log_append(APP_EVENT_WARNING, CONTROL_SOURCE_LOCAL, "low oxygen detected");
                }
                oxygen_recovered_since_ms = 0;
                if (!state.air_on && now - low_oxygen_since_ms >= cfg.dissolved_oxygen_confirm_ms) {
                    char reason[64];
                    control_request_air(true, CONTROL_SOURCE_LOCAL, reason, sizeof(reason));
                }
            } else {
                if (low_oxygen_since_ms != 0 || state.low_oxygen_alarm) {
                    set_low_oxygen_alarm(false);
                    app_event_log_append(APP_EVENT_INFO, CONTROL_SOURCE_LOCAL, "oxygen recovered");
                }
                low_oxygen_since_ms = 0;
            }

            if (state.dissolved_oxygen_mg_l > cfg.dissolved_oxygen_stop_mg_l) {
                if (oxygen_recovered_since_ms == 0) {
                    oxygen_recovered_since_ms = now;
                }
                if (state.air_on && now - oxygen_recovered_since_ms >= cfg.dissolved_oxygen_confirm_ms) {
                    char reason[64];
                    control_request_air(false, CONTROL_SOURCE_LOCAL, reason, sizeof(reason));
                }
            } else {
                oxygen_recovered_since_ms = 0;
            }
        } else {
            if (state.low_oxygen_alarm) {
                set_low_oxygen_alarm(false);
            }
            low_oxygen_since_ms = 0;
            oxygen_recovered_since_ms = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

void app_core_start_control_task(void)
{
    if (!s_control_task_started) {
        s_control_task_started = true;
        xTaskCreate(control_task, "control_task", 4096, NULL, 6, NULL);
    }
}
