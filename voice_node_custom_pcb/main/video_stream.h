#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t video_stream_start(const char *uri);
esp_err_t video_stream_stop(void);
bool video_stream_is_ready(void);
esp_err_t video_stream_send_jpeg(const void *data, size_t len, uint32_t frame_id, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
