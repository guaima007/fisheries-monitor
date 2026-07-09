// voice_ws.h — WebSocket client component
// Connects to PC voice_gateway.py for upstream PCM and downstream TTS
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*voice_ws_recv_cb)(const void *data, size_t len);
typedef void (*voice_ws_text_cb)(const char *data, size_t len);

esp_err_t voice_ws_init(const char *uri);
esp_err_t voice_ws_start(void);
esp_err_t voice_ws_stop(void);
bool voice_ws_is_connected(void);
bool voice_ws_is_ready(void);
esp_err_t voice_ws_send_pcm(const void *data, size_t len, uint32_t timeout_ms);
esp_err_t voice_ws_send_text(const char *text, uint32_t timeout_ms);
esp_err_t voice_ws_set_recv_callback(voice_ws_recv_cb cb);
esp_err_t voice_ws_set_text_callback(voice_ws_text_cb cb);

#ifdef __cplusplus
}
#endif
