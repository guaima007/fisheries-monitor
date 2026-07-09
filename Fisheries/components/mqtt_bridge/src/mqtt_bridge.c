#include "mqtt_bridge.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_core.h"
#include "cJSON.h"
#include "esp_check.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "voice_player.h"

static const char *TAG = "mqtt_bridge";

static esp_mqtt_client_handle_t s_client;
static bool s_started;
static bool s_connected;
static uint32_t s_last_event_id;
static char s_topic_state[96];
static char s_topic_event[96];
static char s_topic_cmd[96];
static char s_topic_cmd_ack[96];
static char s_topic_agent_history[96];
static char s_topic_vision_event[96];
static char s_topic_vision_llm_result[96];

static void make_topic(char *out, size_t out_len, const char *suffix)
{
    snprintf(out, out_len, "%s/%s", CONFIG_FISHERIES_MQTT_TOPIC_PREFIX, suffix);
}

static cJSON *create_state_json(void)
{
    app_state_snapshot_t state;
    app_state_get_snapshot(&state);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "device_id", CONFIG_FISHERIES_MQTT_DEVICE_ID);
    cJSON_AddNumberToObject(root, "uptime_ms", state.uptime_ms);
    cJSON_AddNumberToObject(root, "temperature_c", state.temperature_c);
    cJSON_AddBoolToObject(root, "temperature_valid", state.temperature_valid);
    cJSON_AddBoolToObject(root, "ads_ok", state.ads_ok);
    cJSON_AddNumberToObject(root, "ads_a0_mv", state.ads_a0_mv);
    cJSON_AddNumberToObject(root, "ads_a1_mv", state.ads_a1_mv);
    cJSON_AddNumberToObject(root, "dissolved_oxygen_mg_l", state.dissolved_oxygen_mg_l);
    cJSON_AddStringToObject(root, "water_level", app_water_level_to_str(state.water_level));
    cJSON_AddBoolToObject(root, "air_on", state.air_on);
    cJSON_AddBoolToObject(root, "water_on", state.water_on);
    cJSON_AddBoolToObject(root, "auto_mode", state.auto_mode);
    cJSON_AddBoolToObject(root, "low_oxygen_alarm", state.low_oxygen_alarm);
    cJSON_AddBoolToObject(root, "temp_low_alarm", state.temp_low_alarm);
    cJSON_AddBoolToObject(root, "temp_high_alarm", state.temp_high_alarm);
    cJSON_AddBoolToObject(root, "wifi_connected", state.wifi_connected);
    cJSON_AddBoolToObject(root, "mqtt_connected", state.mqtt_connected);
    cJSON_AddStringToObject(root, "ip_addr", state.ip_addr);
    cJSON_AddNumberToObject(root, "wifi_rssi", state.wifi_rssi);
    cJSON_AddNumberToObject(root, "free_heap", state.free_heap);
    cJSON_AddNumberToObject(root, "free_psram", state.free_psram);
    return root;
}

static void publish_json(const char *topic, cJSON *root)
{
    if (!s_connected || s_client == NULL || topic == NULL || root == NULL) {
        return;
    }

    char *text = cJSON_PrintUnformatted(root);
    if (text == NULL) {
        return;
    }
    esp_mqtt_client_publish(s_client, topic, text, 0, 1, 0);
    cJSON_free(text);
}

static void publish_state(void)
{
    cJSON *root = create_state_json();
    publish_json(s_topic_state, root);
    cJSON_Delete(root);
}

static void publish_event_if_new(void)
{
    app_event_log_entry_t entry;
    if (app_event_log_get_recent(&entry, 1) != 1 || entry.id == s_last_event_id) {
        return;
    }
    s_last_event_id = entry.id;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "device_id", CONFIG_FISHERIES_MQTT_DEVICE_ID);
    cJSON_AddNumberToObject(root, "id", entry.id);
    cJSON_AddNumberToObject(root, "timestamp_ms", entry.timestamp_ms);
    cJSON_AddStringToObject(root, "type", app_event_type_to_str(entry.type));
    cJSON_AddStringToObject(root, "source", control_source_to_str(entry.source));
    cJSON_AddStringToObject(root, "message", entry.message);
    publish_json(s_topic_event, root);
    cJSON_Delete(root);
}

static void publish_cmd_ack(const char *request_id, esp_err_t err, const char *reason)
{
    app_state_snapshot_t state;
    app_state_get_snapshot(&state);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "device_id", CONFIG_FISHERIES_MQTT_DEVICE_ID);
    cJSON_AddStringToObject(root, "request_id", request_id != NULL ? request_id : "");
    cJSON_AddBoolToObject(root, "ok", err == ESP_OK);
    cJSON_AddStringToObject(root, "reason", reason != NULL ? reason : "");
    if (err != ESP_OK) {
        cJSON_AddStringToObject(root, "error", esp_err_to_name(err));
    }
    cJSON_AddBoolToObject(root, "air_on", state.air_on);
    cJSON_AddBoolToObject(root, "water_on", state.water_on);
    publish_json(s_topic_cmd_ack, root);
    cJSON_Delete(root);
}

static void play_cmd_voice(const char *target, bool on, esp_err_t err, const char *reason)
{
    if (target == NULL) {
        return;
    }

    if (strcmp(target, "air") == 0 && err == ESP_OK) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_play(on ? VOICE_PROMPT_AIR_ON_OK : VOICE_PROMPT_AIR_OFF_OK));
    } else if (strcmp(target, "water") == 0 && err == ESP_OK) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_play(on ? VOICE_PROMPT_WATER_ON_OK : VOICE_PROMPT_WATER_OFF_OK));
    } else if (strcmp(target, "water") == 0 && on && reason != NULL && strcmp(reason, "low water protection") == 0) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_play(VOICE_PROMPT_WATER_LOW_REJECT));
    }
}

static void handle_cmd_json(cJSON *json)
{
    int64_t t_cmd_recv = esp_timer_get_time();
    const cJSON *request_id = cJSON_GetObjectItem(json, "request_id");
    const cJSON *target = cJSON_GetObjectItem(json, "target");
    const cJSON *on = cJSON_GetObjectItem(json, "on");

    char reason[64] = "bad request";
    esp_err_t err = ESP_ERR_INVALID_ARG;
    const char *request_id_text = cJSON_IsString(request_id) ? request_id->valuestring : "";
    const char *target_text = cJSON_IsString(target) ? target->valuestring : NULL;
    bool on_value = cJSON_IsTrue(on);

    if (cJSON_IsString(target) && cJSON_IsBool(on)) {
        if (strcmp(target->valuestring, "air") == 0) {
            err = control_request_air(on_value, CONTROL_SOURCE_AGENT, reason, sizeof(reason));
        } else if (strcmp(target->valuestring, "water") == 0) {
            err = control_request_water(on_value, CONTROL_SOURCE_AGENT, reason, sizeof(reason));
        }
    } else {
        const cJSON *mode = cJSON_GetObjectItem(json, "mode");
        if (cJSON_IsString(mode)) {
            if (strcmp(mode->valuestring, "auto") == 0) {
                err = control_set_mode(true, CONTROL_SOURCE_AGENT);
                snprintf(reason, sizeof(reason), "ok");
            } else if (strcmp(mode->valuestring, "manual") == 0) {
                err = control_set_mode(false, CONTROL_SOURCE_AGENT);
                snprintf(reason, sizeof(reason), "ok");
            }
        }
    }

    publish_cmd_ack(request_id_text, err, reason);
    int64_t t_control_done = esp_timer_get_time();
    if (cJSON_IsString(target) && cJSON_IsBool(on)) {
        play_cmd_voice(target_text, on_value, err, reason);
    }
    int64_t t_voice_start = esp_timer_get_time();
    ESP_LOGI(TAG, "latency: cmd_recv=%lld control_done=%lld voice_start=%lld target=%s on=%d request_id=%s",
             (long long)t_cmd_recv, (long long)t_control_done, (long long)t_voice_start,
             target_text != NULL ? target_text : "(none)", (int)on_value, request_id_text);
}

static void handle_agent_history_json(cJSON *json)
{
    const cJSON *summary = cJSON_GetObjectItem(json, "summary");
    const cJSON *message = cJSON_GetObjectItem(json, "message");
    const cJSON *voice_id = cJSON_GetObjectItem(json, "voice_id");
    const char *text = NULL;
    if (cJSON_IsString(summary)) {
        text = summary->valuestring;
    } else if (cJSON_IsString(message)) {
        text = message->valuestring;
    }

    if (text != NULL) {
        app_core_note_agent_seen();
        app_event_log_append(APP_EVENT_AGENT, CONTROL_SOURCE_AGENT, text);
    }

    if (cJSON_IsString(voice_id)) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_play_id(voice_id->valuestring));
    }
}

static void handle_vision_event_json(cJSON *json)
{
    const cJSON *type = cJSON_GetObjectItem(json, "type");
    if (cJSON_IsString(type) && strcmp(type->valuestring, "fish_detection") == 0) {
        const cJSON *risk_level = cJSON_GetObjectItem(json, "risk_level");
        const cJSON *fish_count = cJSON_GetObjectItem(json, "fish_count");
        const cJSON *reason = cJSON_GetObjectItem(json, "reason");
        const cJSON *classes_seen = cJSON_GetObjectItem(json, "classes_seen");
        const char *risk_text = cJSON_IsString(risk_level) ? risk_level->valuestring : "unknown";

        char seen[48] = "";
        if (cJSON_IsArray(classes_seen)) {
            int count = cJSON_GetArraySize(classes_seen);
            for (int i = 0; i < count; i++) {
                const cJSON *item = cJSON_GetArrayItem(classes_seen, i);
                if (!cJSON_IsString(item)) {
                    continue;
                }
                const char *short_name = item->valuestring;
                if (strcmp(short_name, "fish_black") == 0) {
                    short_name = "black";
                } else if (strcmp(short_name, "fish_red_white") == 0) {
                    short_name = "red/white";
                } else if (strcmp(short_name, "fish_yellow") == 0) {
                    short_name = "yellow";
                }
                size_t used = strlen(seen);
                snprintf(seen + used, sizeof(seen) - used, "%s%s", used > 0 ? "," : "", short_name);
            }
        }

        char msg[128];
        if (strcmp(risk_text, "normal") == 0) {
            snprintf(msg,
                     sizeof(msg),
                     "VISION fish=%d %s OK",
                     cJSON_IsNumber(fish_count) ? fish_count->valueint : -1,
                     seen[0] != '\0' ? seen : "none");
        } else {
            snprintf(msg,
                     sizeof(msg),
                     "VISION %s",
                     cJSON_IsString(reason) ? reason->valuestring : "fish risk");
        }
        app_event_log_append(APP_EVENT_AGENT, CONTROL_SOURCE_AGENT, msg);
        ESP_LOGI(TAG, "vision fish event: %s", msg);
        return;
    }

    const cJSON *risk_level = cJSON_GetObjectItem(json, "risk_level");
    const cJSON *class_name = cJSON_GetObjectItem(json, "class_name");
    const cJSON *risk_score = cJSON_GetObjectItem(json, "risk_score");
    const cJSON *reason = cJSON_GetObjectItem(json, "reason_zh");

    if (!cJSON_IsString(risk_level) || strcmp(risk_level->valuestring, "normal") == 0) {
        return;
    }

    char msg[128];
    snprintf(msg,
             sizeof(msg),
             "VISION %s %s score=%d",
             risk_level->valuestring,
             cJSON_IsString(class_name) ? class_name->valuestring : "unknown",
             cJSON_IsNumber(risk_score) ? risk_score->valueint : -1);
    app_event_log_append(APP_EVENT_AGENT, CONTROL_SOURCE_AGENT, msg);

    if (cJSON_IsString(reason)) {
        ESP_LOGI(TAG, "vision event: %s", reason->valuestring);
    }
}

static void handle_vision_llm_result_json(cJSON *json)
{
    const cJSON *water_risk = cJSON_GetObjectItem(json, "water_risk");
    const cJSON *fish_risk = cJSON_GetObjectItem(json, "fish_risk");
    const cJSON *confidence = cJSON_GetObjectItem(json, "confidence");
    const cJSON *summary = cJSON_GetObjectItem(json, "summary_zh");
    const cJSON *advice = cJSON_GetObjectItem(json, "advice_zh");

    const char *risk_text = cJSON_IsString(water_risk) ? water_risk->valuestring : "unknown";
    const char *fish_text = cJSON_IsString(fish_risk) ? fish_risk->valuestring : "unknown";
    const char *summary_text = cJSON_IsString(summary) ? summary->valuestring : NULL;
    const char *advice_text = cJSON_IsString(advice) ? advice->valuestring : NULL;
    int confidence_value = cJSON_IsNumber(confidence) ? confidence->valueint : -1;

    char msg[128];
    snprintf(msg,
             sizeof(msg),
             "LLM water=%s fish=%s conf=%d %s",
             risk_text,
             fish_text,
             confidence_value,
             summary_text != NULL ? summary_text : "");
    app_core_note_agent_seen();
    app_event_log_append(APP_EVENT_AGENT, CONTROL_SOURCE_AGENT, msg);

    if (advice_text != NULL) {
        ESP_LOGI(TAG, "vision llm advice: %s", advice_text);
    }
}

static bool topic_matches(const esp_mqtt_event_handle_t event, const char *topic)
{
    size_t len = strlen(topic);
    return event->topic_len == (int)len && strncmp(event->topic, topic, len) == 0;
}

static void handle_data(const esp_mqtt_event_handle_t event)
{
    if (event->data_len <= 0 || event->data_len >= 2048) {
        ESP_LOGW(TAG, "ignore mqtt payload len=%d", event->data_len);
        return;
    }
    if (event->total_data_len > event->data_len) {
        ESP_LOGW(TAG, "fragmented mqtt payload is not supported yet");
        return;
    }

    char payload[2048];
    memcpy(payload, event->data, event->data_len);
    payload[event->data_len] = '\0';

    cJSON *json = cJSON_Parse(payload);
    if (json == NULL) {
        ESP_LOGW(TAG, "invalid mqtt json");
        return;
    }

    if (topic_matches(event, s_topic_cmd)) {
        handle_cmd_json(json);
    } else if (topic_matches(event, s_topic_agent_history)) {
        handle_agent_history_json(json);
    } else if (topic_matches(event, s_topic_vision_event)) {
        handle_vision_event_json(json);
    } else if (topic_matches(event, s_topic_vision_llm_result)) {
        handle_vision_llm_result_json(json);
    }
    cJSON_Delete(json);
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)handler_args;
    (void)base;
    esp_mqtt_event_handle_t event = event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        s_connected = true;
        app_core_set_mqtt_status(true);
        app_event_log_append(APP_EVENT_INFO, CONTROL_SOURCE_LOCAL, "MQTT connected");
        esp_mqtt_client_subscribe(s_client, s_topic_cmd, 1);
        esp_mqtt_client_subscribe(s_client, s_topic_agent_history, 1);
        esp_mqtt_client_subscribe(s_client, s_topic_vision_event, 1);
        esp_mqtt_client_subscribe(s_client, s_topic_vision_llm_result, 1);
        ESP_LOGI(TAG,
                 "connected; subscribed to %s, %s, %s and %s",
                 s_topic_cmd,
                 s_topic_agent_history,
                 s_topic_vision_event,
                 s_topic_vision_llm_result);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        app_core_set_mqtt_status(false);
        ESP_LOGW(TAG, "MQTT disconnected");
        break;
    case MQTT_EVENT_DATA:
        handle_data(event);
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGW(TAG, "MQTT error");
        break;
    default:
        break;
    }
}

static void mqtt_publish_task(void *arg)
{
    (void)arg;
    while (1) {
        if (s_connected) {
            publish_state();
            publish_event_if_new();
        }
        vTaskDelay(pdMS_TO_TICKS(CONFIG_FISHERIES_MQTT_STATE_PERIOD_MS));
    }
}

esp_err_t mqtt_bridge_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    s_started = true;

    if (CONFIG_FISHERIES_MQTT_BROKER_URI[0] == '\0') {
        app_event_log_append(APP_EVENT_WARNING, CONTROL_SOURCE_LOCAL, "MQTT broker not configured");
        ESP_LOGW(TAG, "CONFIG_FISHERIES_MQTT_BROKER_URI is empty; MQTT bridge disabled");
        return ESP_OK;
    }

    make_topic(s_topic_state, sizeof(s_topic_state), "state");
    make_topic(s_topic_event, sizeof(s_topic_event), "event");
    make_topic(s_topic_cmd, sizeof(s_topic_cmd), "cmd");
    make_topic(s_topic_cmd_ack, sizeof(s_topic_cmd_ack), "cmd_ack");
    make_topic(s_topic_agent_history, sizeof(s_topic_agent_history), "agent/history");
    make_topic(s_topic_vision_event, sizeof(s_topic_vision_event), "vision/event");
    make_topic(s_topic_vision_llm_result, sizeof(s_topic_vision_llm_result), "vision/llm_result");

    esp_mqtt_client_config_t mqtt_config = {
        .broker.address.uri = CONFIG_FISHERIES_MQTT_BROKER_URI,
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
        .credentials.client_id = CONFIG_FISHERIES_MQTT_DEVICE_ID,
        .credentials.username = CONFIG_FISHERIES_MQTT_USERNAME,
        .credentials.authentication.password = CONFIG_FISHERIES_MQTT_PASSWORD,
    };

    s_client = esp_mqtt_client_init(&mqtt_config);
    ESP_RETURN_ON_FALSE(s_client != NULL, ESP_ERR_NO_MEM, TAG, "mqtt client init failed");
    ESP_RETURN_ON_ERROR(esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL),
                        TAG,
                        "mqtt event register failed");
    ESP_RETURN_ON_ERROR(esp_mqtt_client_start(s_client), TAG, "mqtt client start failed");

    BaseType_t ok = xTaskCreate(mqtt_publish_task, "mqtt_pub", 6144, NULL, 4, NULL);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "mqtt publish task failed");
    ESP_LOGI(TAG, "MQTT bridge started: %s", CONFIG_FISHERIES_MQTT_BROKER_URI);
    return ESP_OK;
}
