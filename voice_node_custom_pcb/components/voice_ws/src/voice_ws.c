// voice_ws.c — WebSocket client for voice_gateway.py

#include "voice_ws.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <string.h>

#ifndef CONFIG_VOICE_NODE_ID
#define CONFIG_VOICE_NODE_ID "voice-node-custom-pcb"
#endif
#ifndef CONFIG_VOICE_NODE_PROTOCOL_VERSION
#define CONFIG_VOICE_NODE_PROTOCOL_VERSION 1
#endif
#ifndef CONFIG_VOICE_NODE_SAMPLE_RATE
#define CONFIG_VOICE_NODE_SAMPLE_RATE 16000
#endif
#ifndef CONFIG_VOICE_NODE_PCM_CHUNK_MS
#define CONFIG_VOICE_NODE_PCM_CHUNK_MS 20
#endif
#ifndef CONFIG_VOICE_NODE_SPK_SAMPLE_RATE
#define CONFIG_VOICE_NODE_SPK_SAMPLE_RATE 24000
#endif
#ifndef CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS
#define CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS 250
#endif
#ifndef CONFIG_VOICE_NODE_WS_RECONNECT_MS
#define CONFIG_VOICE_NODE_WS_RECONNECT_MS 2000
#endif

static const char *TAG = "voice_ws";

static esp_websocket_client_handle_t s_ws;
static SemaphoreHandle_t s_send_lock;
static volatile bool s_connected;
static volatile bool s_ready;
static voice_ws_recv_cb s_recv_cb;
static voice_ws_text_cb s_text_cb;

static bool text_contains(const char *data, size_t len, const char *needle)
{
    size_t needle_len = strlen(needle);
    if (needle_len == 0 || len < needle_len) return false;
    for (size_t i = 0; i + needle_len <= len; i++) {
        if (memcmp(data + i, needle, needle_len) == 0) return true;
    }
    return false;
}

static esp_err_t send_hello(void)
{
    char hello[384];
    int len = snprintf(hello, sizeof(hello),
                       "{\"type\":\"hello\",\"version\":%d,\"node_id\":\"%s\","
                       "\"upstream\":{\"encoding\":\"pcm_s16le\",\"sample_rate\":%d,\"channels\":1,\"chunk_ms\":%d},"
                       "\"downstream\":{\"encoding\":\"pcm_s16le\",\"sample_rate\":%d,\"channels\":1}}",
                       CONFIG_VOICE_NODE_PROTOCOL_VERSION,
                       CONFIG_VOICE_NODE_ID,
                       CONFIG_VOICE_NODE_SAMPLE_RATE,
                       CONFIG_VOICE_NODE_PCM_CHUNK_MS,
                       CONFIG_VOICE_NODE_SPK_SAMPLE_RATE);
    if (len <= 0 || len >= (int)sizeof(hello)) return ESP_ERR_INVALID_SIZE;
    esp_err_t err = voice_ws_send_text(hello, CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
    if (err == ESP_OK) ESP_LOGI(TAG, "hello sent");
    return err;
}

static void handle_text_frame(const char *data, size_t len)
{
    if (text_contains(data, len, "\"type\"")) {
        if (text_contains(data, len, "hello_ack")) {
            if (text_contains(data, len, "\"ok\":true") || text_contains(data, len, "\"ok\": true")) {
                s_ready = true;
                ESP_LOGI(TAG, "hello_ack ok, stream ready");
            } else {
                s_ready = false;
                ESP_LOGW(TAG, "hello_ack rejected: %.*s", (int)len, data);
            }
        } else if (text_contains(data, len, "error")) {
            ESP_LOGW(TAG, "gateway error: %.*s", (int)len, data);
        } else {
            ESP_LOGD(TAG, "text: %.*s", (int)len, data);
        }
    }
    if (s_text_cb) s_text_cb(data, len);
}

static void ws_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_websocket_event_data_t *evt = (esp_websocket_event_data_t *)data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        s_connected = true;
        s_ready = false;
        ESP_LOGI(TAG, "connected to gateway");
        if (send_hello() != ESP_OK) ESP_LOGW(TAG, "hello send failed");
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        s_connected = false;
        s_ready = false;
        ESP_LOGW(TAG, "disconnected (will auto-reconnect)");
        break;
    case WEBSOCKET_EVENT_DATA:
        if (evt->data_len > 0 && evt->op_code == WS_TRANSPORT_OPCODES_BINARY) {
            if (s_recv_cb) s_recv_cb(evt->data_ptr, evt->data_len);
        } else if (evt->data_len > 0 && evt->op_code == WS_TRANSPORT_OPCODES_TEXT) {
            handle_text_frame(evt->data_ptr, evt->data_len);
        }
        break;
    case WEBSOCKET_EVENT_ERROR:
        ESP_LOGE(TAG, "websocket error");
        s_connected = false;
        s_ready = false;
        break;
    default:
        break;
    }
}

esp_err_t voice_ws_init(const char *uri)
{
    ESP_RETURN_ON_FALSE(uri != NULL, ESP_ERR_INVALID_ARG, TAG, "uri is null");
    s_send_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_send_lock != NULL, ESP_ERR_NO_MEM, TAG, "lock create failed");

    esp_websocket_client_config_t cfg = {
        .uri = uri,
        .network_timeout_ms = 5000,
        .reconnect_timeout_ms = CONFIG_VOICE_NODE_WS_RECONNECT_MS,
        .buffer_size = 4096,
    };
    s_ws = esp_websocket_client_init(&cfg);
    ESP_RETURN_ON_FALSE(s_ws != NULL, ESP_FAIL, TAG, "client init failed");

    esp_err_t err = esp_websocket_register_events(s_ws, WEBSOCKET_EVENT_ANY, ws_event_handler, NULL);
    ESP_RETURN_ON_ERROR(err, TAG, "register events failed");
    ESP_LOGI(TAG, "ws client initialized, uri=%s", uri);
    return ESP_OK;
}

esp_err_t voice_ws_start(void)
{
    ESP_RETURN_ON_FALSE(s_ws != NULL, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    return esp_websocket_client_start(s_ws);
}

esp_err_t voice_ws_stop(void)
{
    if (s_ws == NULL) return ESP_ERR_INVALID_STATE;
    esp_err_t err = esp_websocket_client_destroy(s_ws);
    s_ws = NULL;
    s_connected = false;
    s_ready = false;
    if (s_send_lock != NULL) { vSemaphoreDelete(s_send_lock); s_send_lock = NULL; }
    return err;
}

bool voice_ws_is_connected(void)
{
    return s_connected && s_ws != NULL && esp_websocket_client_is_connected(s_ws);
}

bool voice_ws_is_ready(void)
{
    return s_ready && voice_ws_is_connected();
}

esp_err_t voice_ws_send_text(const char *text, uint32_t timeout_ms)
{
    if (!voice_ws_is_connected()) return ESP_ERR_INVALID_STATE;
    if (text == NULL) return ESP_ERR_INVALID_ARG;
    size_t len = strlen(text);
    TickType_t ticks = pdMS_TO_TICKS(timeout_ms);
    if (xSemaphoreTake(s_send_lock, ticks) != pdTRUE) return ESP_ERR_TIMEOUT;
    int sent = esp_websocket_client_send_text(s_ws, text, (int)len, ticks);
    xSemaphoreGive(s_send_lock);
    if (sent < 0 || (size_t)sent != len) return ESP_FAIL;
    return ESP_OK;
}

esp_err_t voice_ws_send_pcm(const void *data, size_t len, uint32_t timeout_ms)
{
    if (!voice_ws_is_ready()) return ESP_ERR_INVALID_STATE;
    if (data == NULL || len == 0) return ESP_ERR_INVALID_ARG;
    TickType_t ticks = pdMS_TO_TICKS(timeout_ms);
    if (xSemaphoreTake(s_send_lock, ticks) != pdTRUE) return ESP_ERR_TIMEOUT;
    int sent = esp_websocket_client_send_bin(s_ws, (const char *)data, (int)len, ticks);
    xSemaphoreGive(s_send_lock);
    if (sent < 0 || (size_t)sent != len) return ESP_FAIL;
    return ESP_OK;
}

esp_err_t voice_ws_set_recv_callback(voice_ws_recv_cb cb)
{
    s_recv_cb = cb;
    return ESP_OK;
}

esp_err_t voice_ws_set_text_callback(voice_ws_text_cb cb)
{
    s_text_cb = cb;
    return ESP_OK;
}
