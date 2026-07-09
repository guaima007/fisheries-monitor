#include "video_stream.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#ifndef CONFIG_VISION_NODE_ID
#define CONFIG_VISION_NODE_ID "vision-node-custom-pcb"
#endif
#ifndef CONFIG_VIDEO_STREAM_RECONNECT_MS
#define CONFIG_VIDEO_STREAM_RECONNECT_MS 2000
#endif

static const char *TAG = "video_stream";

typedef struct {
    uint8_t *data;
    size_t len;
    uint32_t frame_id;
    uint32_t timeout_ms;
} video_frame_t;

static esp_websocket_client_handle_t s_ws;
static SemaphoreHandle_t s_send_lock;
static SemaphoreHandle_t s_frame_lock;
static SemaphoreHandle_t s_frame_ready;
static volatile bool s_connected;
static volatile bool s_ready;
static volatile bool s_stream_running;
static video_frame_t s_pending;
static TaskHandle_t s_sender_task;
static volatile uint32_t s_dropped_frames;
static volatile uint32_t s_sent_frames;
static volatile uint32_t s_failed_frames;

static void free_frame(video_frame_t *frame)
{
    if (frame->data != NULL) {
        free(frame->data);
    }
    memset(frame, 0, sizeof(*frame));
}

static esp_err_t send_hello(void)
{
    char hello[256];
    int len = snprintf(hello,
                       sizeof(hello),
                       "{\"type\":\"hello\",\"node_id\":\"%s\",\"encoding\":\"jpeg\",\"source\":\"ov2640\"}",
                       CONFIG_VISION_NODE_ID);
    if (len <= 0 || len >= (int)sizeof(hello)) {
        return ESP_ERR_INVALID_SIZE;
    }
    int sent = esp_websocket_client_send_text(s_ws, hello, len, pdMS_TO_TICKS(500));
    return sent == len ? ESP_OK : ESP_FAIL;
}

static void ws_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_websocket_event_data_t *evt = (esp_websocket_event_data_t *)data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        s_connected = true;
        s_ready = false;
        ESP_LOGI(TAG, "connected");
        if (send_hello() == ESP_OK) {
            s_ready = true;
            ESP_LOGI(TAG, "stream ready");
        } else {
            ESP_LOGW(TAG, "hello send failed");
        }
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        s_connected = false;
        s_ready = false;
        ESP_LOGW(TAG, "disconnected");
        break;
    case WEBSOCKET_EVENT_DATA:
        if (evt->op_code == WS_TRANSPORT_OPCODES_TEXT && evt->data_len > 0) {
            ESP_LOGD(TAG, "text: %.*s", evt->data_len, evt->data_ptr);
        }
        break;
    case WEBSOCKET_EVENT_ERROR:
        s_connected = false;
        s_ready = false;
        ESP_LOGW(TAG, "websocket error");
        break;
    default:
        break;
    }
}

static void video_sender_task(void *arg)
{
    (void)arg;
    while (s_stream_running) {
        xSemaphoreTake(s_frame_ready, portMAX_DELAY);
        if (!s_stream_running) {
            break;
        }

        video_frame_t frame = {0};
        if (xSemaphoreTake(s_frame_lock, portMAX_DELAY) == pdTRUE) {
            frame = s_pending;
            memset(&s_pending, 0, sizeof(s_pending));
            xSemaphoreGive(s_frame_lock);
        }
        if (frame.data == NULL || frame.len == 0) {
            continue;
        }
        if (!video_stream_is_ready()) {
            free_frame(&frame);
            continue;
        }

        TickType_t ticks = pdMS_TO_TICKS(frame.timeout_ms);
        if (xSemaphoreTake(s_send_lock, ticks) != pdTRUE) {
            s_failed_frames++;
            free_frame(&frame);
            continue;
        }
        int sent = esp_websocket_client_send_bin(s_ws, (const char *)frame.data, (int)frame.len, ticks);
        xSemaphoreGive(s_send_lock);
        if (sent < 0 || (size_t)sent != frame.len) {
            s_failed_frames++;
            s_ready = false;
            ESP_LOGW(TAG, "async send failed frame=%lu sent=%d len=%u dropped=%lu failed=%lu",
                     (unsigned long)frame.frame_id,
                     sent,
                     (unsigned)frame.len,
                     (unsigned long)s_dropped_frames,
                     (unsigned long)s_failed_frames);
        } else {
            s_sent_frames++;
            if ((s_sent_frames % 100) == 0) {
                ESP_LOGI(TAG, "async sent=%lu dropped=%lu failed=%lu last_len=%u",
                         (unsigned long)s_sent_frames,
                         (unsigned long)s_dropped_frames,
                         (unsigned long)s_failed_frames,
                         (unsigned)frame.len);
            }
        }
        free_frame(&frame);
    }

    if (s_frame_lock != NULL && xSemaphoreTake(s_frame_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        free_frame(&s_pending);
        xSemaphoreGive(s_frame_lock);
    }
    s_sender_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t video_stream_start(const char *uri)
{
    ESP_RETURN_ON_FALSE(uri != NULL && uri[0] != '\0', ESP_ERR_INVALID_ARG, TAG, "uri is empty");
    if (s_stream_running) {
        return ESP_OK;
    }
    s_send_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_send_lock != NULL, ESP_ERR_NO_MEM, TAG, "lock alloc failed");
    s_frame_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_frame_lock != NULL, ESP_ERR_NO_MEM, TAG, "frame lock alloc failed");
    s_frame_ready = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_frame_ready != NULL, ESP_ERR_NO_MEM, TAG, "frame signal alloc failed");

    esp_websocket_client_config_t cfg = {
        .uri = uri,
        .network_timeout_ms = 5000,
        .reconnect_timeout_ms = CONFIG_VIDEO_STREAM_RECONNECT_MS,
        .buffer_size = 4096,
    };
    s_ws = esp_websocket_client_init(&cfg);
    ESP_RETURN_ON_FALSE(s_ws != NULL, ESP_FAIL, TAG, "client init failed");
    ESP_RETURN_ON_ERROR(esp_websocket_register_events(s_ws, WEBSOCKET_EVENT_ANY, ws_event_handler, NULL),
                        TAG,
                        "register events failed");
    s_stream_running = true;
    BaseType_t task_ok = xTaskCreatePinnedToCore(video_sender_task,
                                                 "video_sender",
                                                 4096,
                                                 NULL,
                                                 4,
                                                 &s_sender_task,
                                                 0);
    if (task_ok != pdPASS) {
        s_stream_running = false;
        s_sender_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(esp_websocket_client_start(s_ws), TAG, "start failed");
    ESP_LOGI(TAG, "video websocket started: %s", uri);
    return ESP_OK;
}

esp_err_t video_stream_stop(void)
{
    if (!s_stream_running && s_ws == NULL) {
        return ESP_OK;
    }

    s_stream_running = false;
    s_ready = false;
    s_connected = false;
    if (s_frame_ready != NULL) {
        xSemaphoreGive(s_frame_ready);
    }
    for (int i = 0; i < 50 && s_sender_task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    if (s_ws != NULL) {
        esp_websocket_client_stop(s_ws);
        esp_websocket_client_destroy(s_ws);
        s_ws = NULL;
    }
    if (s_send_lock != NULL) {
        vSemaphoreDelete(s_send_lock);
        s_send_lock = NULL;
    }
    if (s_frame_lock != NULL) {
        vSemaphoreDelete(s_frame_lock);
        s_frame_lock = NULL;
    }
    if (s_frame_ready != NULL) {
        vSemaphoreDelete(s_frame_ready);
        s_frame_ready = NULL;
    }
    memset(&s_pending, 0, sizeof(s_pending));
    ESP_LOGI(TAG, "video websocket stopped");
    return ESP_OK;
}

bool video_stream_is_ready(void)
{
    return s_stream_running && s_ready && s_connected && s_ws != NULL && esp_websocket_client_is_connected(s_ws);
}

esp_err_t video_stream_send_jpeg(const void *data, size_t len, uint32_t frame_id, uint32_t timeout_ms)
{
    if (!video_stream_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_frame_lock == NULL || s_frame_ready == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t *copy = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (copy == NULL) {
        copy = malloc(len);
    }
    if (copy == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, data, len);

    video_frame_t frame = {
        .data = copy,
        .len = len,
        .frame_id = frame_id,
        .timeout_ms = timeout_ms,
    };
    if (xSemaphoreTake(s_frame_lock, 0) != pdTRUE) {
        free_frame(&frame);
        s_dropped_frames++;
        return ESP_ERR_TIMEOUT;
    }
    if (s_pending.data != NULL) {
        free_frame(&s_pending);
        s_dropped_frames++;
    }
    s_pending = frame;
    xSemaphoreGive(s_frame_lock);
    xSemaphoreGive(s_frame_ready);
    return ESP_OK;
}
