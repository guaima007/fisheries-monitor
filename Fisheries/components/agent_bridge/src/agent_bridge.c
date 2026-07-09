#include "agent_bridge.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_core.h"
#include "cJSON.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

static const char *TAG = "agent_bridge";
static httpd_handle_t s_server;
static bool s_event_loop_ready;

static esp_err_t check_auth(httpd_req_t *req)
{
    const char *token = CONFIG_AGENT_BRIDGE_AUTH_TOKEN;
    if (token[0] == '\0') {
        return ESP_OK;
    }

    char expected[96];
    snprintf(expected, sizeof(expected), "Bearer %s", token);

    char auth[128] = {0};
    if (httpd_req_get_hdr_value_str(req, "Authorization", auth, sizeof(auth)) != ESP_OK ||
        strcmp(auth, expected) != 0) {
        httpd_resp_set_status(req, "401 Unauthorized");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"unauthorized\"}");
        return ESP_FAIL;
    }

    app_core_note_agent_seen();
    return ESP_OK;
}

static esp_err_t read_json_body(httpd_req_t *req, cJSON **out)
{
    if (req->content_len <= 0 || req->content_len > 2048) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"bad body\"}");
        return ESP_FAIL;
    }

    char body[2049] = {0};
    int received = 0;
    while (received < req->content_len) {
        int ret = httpd_req_recv(req, body + received, req->content_len - received);
        if (ret <= 0) {
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"recv failed\"}");
            return ESP_FAIL;
        }
        received += ret;
    }

    *out = cJSON_Parse(body);
    if (*out == NULL) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"invalid json\"}");
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void send_json(httpd_req_t *req, cJSON *root)
{
    char *text = cJSON_PrintUnformatted(root);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, text != NULL ? text : "{}");
    cJSON_free(text);
}

static void add_state_json(cJSON *root)
{
    app_state_snapshot_t state;
    app_state_get_snapshot(&state);
    cJSON_AddBoolToObject(root, "ok", true);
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
    cJSON_AddBoolToObject(root, "touch_online", state.touch_online);
    cJSON_AddBoolToObject(root, "wifi_connected", state.wifi_connected);
    cJSON_AddBoolToObject(root, "mqtt_connected", state.mqtt_connected);
    cJSON_AddStringToObject(root, "ip_addr", state.ip_addr);
    cJSON_AddNumberToObject(root, "wifi_rssi", state.wifi_rssi);
    cJSON_AddNumberToObject(root, "agent_last_seen_ms", state.agent_last_seen_ms);
    cJSON_AddNumberToObject(root, "free_heap", state.free_heap);
    cJSON_AddNumberToObject(root, "free_psram", state.free_psram);
}

static void add_config_json(cJSON *root)
{
    app_config_t cfg;
    app_config_get(&cfg);
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "dissolved_oxygen_start_mg_l", cfg.dissolved_oxygen_start_mg_l);
    cJSON_AddNumberToObject(root, "dissolved_oxygen_stop_mg_l", cfg.dissolved_oxygen_stop_mg_l);
    cJSON_AddNumberToObject(root, "dissolved_oxygen_confirm_ms", cfg.dissolved_oxygen_confirm_ms);
    cJSON_AddNumberToObject(root, "water_low_mv", cfg.water_low_mv);
    cJSON_AddNumberToObject(root, "water_normal_mv", cfg.water_normal_mv);
    cJSON_AddNumberToObject(root, "temp_low_c", cfg.temp_low_c);
    cJSON_AddNumberToObject(root, "temp_high_c", cfg.temp_high_c);
    cJSON_AddNumberToObject(root, "air_max_run_ms", cfg.air_max_run_ms);
    cJSON_AddNumberToObject(root, "water_max_run_ms", cfg.water_max_run_ms);
    cJSON_AddNumberToObject(root, "clog_detect_ms", cfg.clog_detect_ms);
}

static esp_err_t state_handler(httpd_req_t *req)
{
    if (check_auth(req) != ESP_OK) {
        return ESP_OK;
    }
    cJSON *root = cJSON_CreateObject();
    add_state_json(root);
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t get_config_handler(httpd_req_t *req)
{
    if (check_auth(req) != ESP_OK) {
        return ESP_OK;
    }
    cJSON *root = cJSON_CreateObject();
    add_config_json(root);
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static void set_if_number(cJSON *json, const char *name, float *target)
{
    cJSON *item = cJSON_GetObjectItem(json, name);
    if (cJSON_IsNumber(item)) {
        *target = (float)item->valuedouble;
    }
}

static void set_if_int(cJSON *json, const char *name, int32_t *target)
{
    cJSON *item = cJSON_GetObjectItem(json, name);
    if (cJSON_IsNumber(item)) {
        *target = item->valueint;
    }
}

static esp_err_t post_config_handler(httpd_req_t *req)
{
    if (check_auth(req) != ESP_OK) {
        return ESP_OK;
    }

    cJSON *json = NULL;
    if (read_json_body(req, &json) != ESP_OK) {
        return ESP_OK;
    }

    app_config_t cfg;
    app_config_get(&cfg);
    set_if_number(json, "dissolved_oxygen_start_mg_l", &cfg.dissolved_oxygen_start_mg_l);
    set_if_number(json, "dissolved_oxygen_stop_mg_l", &cfg.dissolved_oxygen_stop_mg_l);
    set_if_int(json, "dissolved_oxygen_confirm_ms", &cfg.dissolved_oxygen_confirm_ms);
    set_if_number(json, "water_low_mv", &cfg.water_low_mv);
    set_if_number(json, "water_normal_mv", &cfg.water_normal_mv);
    set_if_number(json, "temp_low_c", &cfg.temp_low_c);
    set_if_number(json, "temp_high_c", &cfg.temp_high_c);
    set_if_int(json, "air_max_run_ms", &cfg.air_max_run_ms);
    set_if_int(json, "water_max_run_ms", &cfg.water_max_run_ms);
    set_if_int(json, "clog_detect_ms", &cfg.clog_detect_ms);

    esp_err_t err = app_config_set(&cfg);
    cJSON_Delete(json);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", err == ESP_OK);
    if (err != ESP_OK) {
        cJSON_AddStringToObject(root, "error", esp_err_to_name(err));
    }
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t control_handler(httpd_req_t *req)
{
    if (check_auth(req) != ESP_OK) {
        return ESP_OK;
    }

    cJSON *json = NULL;
    if (read_json_body(req, &json) != ESP_OK) {
        return ESP_OK;
    }

    esp_err_t err = ESP_ERR_INVALID_ARG;
    char reason[64] = "bad request";
    cJSON *mode = cJSON_GetObjectItem(json, "mode");
    if (cJSON_IsString(mode)) {
        if (strcmp(mode->valuestring, "auto") == 0) {
            err = control_set_mode(true, CONTROL_SOURCE_AGENT);
            snprintf(reason, sizeof(reason), "ok");
        } else if (strcmp(mode->valuestring, "manual") == 0) {
            err = control_set_mode(false, CONTROL_SOURCE_AGENT);
            snprintf(reason, sizeof(reason), "ok");
        }
    } else {
        cJSON *target = cJSON_GetObjectItem(json, "target");
        cJSON *on = cJSON_GetObjectItem(json, "on");
        if (cJSON_IsString(target) && cJSON_IsBool(on)) {
            if (strcmp(target->valuestring, "air") == 0) {
                err = control_request_air(cJSON_IsTrue(on), CONTROL_SOURCE_AGENT, reason, sizeof(reason));
            } else if (strcmp(target->valuestring, "water") == 0) {
                err = control_request_water(cJSON_IsTrue(on), CONTROL_SOURCE_AGENT, reason, sizeof(reason));
            }
        }
    }
    cJSON_Delete(json);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", err == ESP_OK);
    cJSON_AddStringToObject(root, "reason", reason);
    if (err != ESP_OK) {
        cJSON_AddStringToObject(root, "error", esp_err_to_name(err));
    }
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t logs_handler(httpd_req_t *req)
{
    if (check_auth(req) != ESP_OK) {
        return ESP_OK;
    }

    app_event_log_entry_t entries[APP_EVENT_LOG_CAPACITY];
    size_t count = app_event_log_get_recent(entries, APP_EVENT_LOG_CAPACITY);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON *array = cJSON_AddArrayToObject(root, "logs");
    for (size_t i = 0; i < count; i++) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "id", entries[i].id);
        cJSON_AddNumberToObject(item, "timestamp_ms", entries[i].timestamp_ms);
        cJSON_AddStringToObject(item, "type", app_event_type_to_str(entries[i].type));
        cJSON_AddStringToObject(item, "source", control_source_to_str(entries[i].source));
        cJSON_AddStringToObject(item, "message", entries[i].message);
        cJSON_AddItemToArray(array, item);
    }
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t agent_history_handler(httpd_req_t *req)
{
    if (check_auth(req) != ESP_OK) {
        return ESP_OK;
    }

    cJSON *json = NULL;
    if (read_json_body(req, &json) != ESP_OK) {
        return ESP_OK;
    }

    const char *msg = NULL;
    cJSON *summary = cJSON_GetObjectItem(json, "summary");
    cJSON *message = cJSON_GetObjectItem(json, "message");
    if (cJSON_IsString(summary)) {
        msg = summary->valuestring;
    } else if (cJSON_IsString(message)) {
        msg = message->valuestring;
    }

    if (msg != NULL) {
        app_core_note_agent_seen();
        app_event_log_append(APP_EVENT_AGENT, CONTROL_SOURCE_AGENT, msg);
    }
    cJSON_Delete(json);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", msg != NULL);
    if (msg == NULL) {
        cJSON_AddStringToObject(root, "error", "missing summary");
    }
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static void register_uri(httpd_handle_t server, const char *uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *))
{
    httpd_uri_t config = {
        .uri = uri,
        .method = method,
        .handler = handler,
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(httpd_register_uri_handler(server, &config));
}

static esp_err_t start_server(void)
{
    if (s_server != NULL) {
        return ESP_OK;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    ESP_RETURN_ON_ERROR(httpd_start(&s_server, &config), TAG, "httpd start failed");
    register_uri(s_server, "/api/state", HTTP_GET, state_handler);
    register_uri(s_server, "/api/config", HTTP_GET, get_config_handler);
    register_uri(s_server, "/api/config", HTTP_POST, post_config_handler);
    register_uri(s_server, "/api/control", HTTP_POST, control_handler);
    register_uri(s_server, "/api/logs", HTTP_GET, logs_handler);
    register_uri(s_server, "/api/agent/history", HTTP_POST, agent_history_handler);
    ESP_LOGI(TAG, "HTTP API started");
    return ESP_OK;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        app_core_set_wifi_status(false, "", 0);
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = event_data;
        char ip[16] = {0};
        esp_ip4addr_ntoa(&event->ip_info.ip, ip, sizeof(ip));
        wifi_ap_record_t ap = {0};
        int rssi = 0;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            rssi = ap.rssi;
        }
        app_core_set_wifi_status(true, ip, rssi);
        app_event_log_append(APP_EVENT_INFO, CONTROL_SOURCE_LOCAL, "Wi-Fi connected");
        ESP_LOGI(TAG, "Wi-Fi connected: %s", ip);
    }
}

esp_err_t agent_bridge_start(void)
{
    if (CONFIG_AGENT_BRIDGE_WIFI_SSID[0] == '\0') {
        app_event_log_append(APP_EVENT_WARNING, CONTROL_SOURCE_LOCAL, "Wi-Fi SSID not configured");
        ESP_LOGW(TAG, "CONFIG_AGENT_BRIDGE_WIFI_SSID is empty; HTTP API disabled");
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init failed");
    if (!s_event_loop_ready) {
        esp_err_t err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return err;
        }
        s_event_loop_ready = true;
    }
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_config), TAG, "wifi init failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, NULL),
                        TAG,
                        "wifi handler failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, NULL),
                        TAG,
                        "ip handler failed");

    wifi_config_t wifi_config = {0};
    snprintf((char *)wifi_config.sta.ssid, sizeof(wifi_config.sta.ssid), "%s", CONFIG_AGENT_BRIDGE_WIFI_SSID);
    snprintf((char *)wifi_config.sta.password, sizeof(wifi_config.sta.password), "%s", CONFIG_AGENT_BRIDGE_WIFI_PASSWORD);
    wifi_config.sta.threshold.authmode = CONFIG_AGENT_BRIDGE_WIFI_PASSWORD[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    wifi_config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "wifi mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi_config), TAG, "wifi config failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start failed");
    ESP_RETURN_ON_ERROR(start_server(), TAG, "server start failed");
    return ESP_OK;
}
