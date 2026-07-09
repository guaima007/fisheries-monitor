#include "wake_detector.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#if CONFIG_VOICE_NODE_WAKE_ENABLE
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"
#endif

static const char *TAG = "wake_detector";

#if CONFIG_VOICE_NODE_WAKE_ENABLE
static const esp_wn_iface_t *s_wn;
static model_iface_data_t *s_model_data;
static int16_t *s_frame_buf;
static size_t s_frame_samples;
static size_t s_frame_pos;
static int64_t s_awake_until_ms;
static bool s_ready;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

esp_err_t wake_detector_init(void)
{
    srmodel_list_t *models = esp_srmodel_init("model");
    if (models == NULL) {
        ESP_LOGW(TAG, "ESP-SR model partition not found");
        return ESP_ERR_NOT_FOUND;
    }

    char *model_name = esp_srmodel_filter(models, ESP_WN_PREFIX, CONFIG_VOICE_NODE_WAKE_MODEL_MATCH);
    if (model_name == NULL) {
        ESP_LOGW(TAG, "WakeNet model matching '%s' not found", CONFIG_VOICE_NODE_WAKE_MODEL_MATCH);
        return ESP_ERR_NOT_FOUND;
    }

    s_wn = esp_wn_handle_from_name(model_name);
    if (s_wn == NULL) {
        ESP_LOGW(TAG, "WakeNet interface unavailable for model %s", model_name);
        return ESP_ERR_NOT_SUPPORTED;
    }

    s_model_data = s_wn->create(model_name, DET_MODE_90);
    if (s_model_data == NULL) {
        ESP_LOGW(TAG, "WakeNet create failed for model %s", model_name);
        return ESP_FAIL;
    }

    int chunk = s_wn->get_samp_chunksize(s_model_data);
    if (chunk <= 0) {
        ESP_LOGW(TAG, "invalid WakeNet chunk size: %d", chunk);
        s_wn->destroy(s_model_data);
        s_model_data = NULL;
        return ESP_FAIL;
    }

    s_frame_samples = (size_t)chunk;
    s_frame_buf = heap_caps_calloc(s_frame_samples, sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (s_frame_buf == NULL) {
        ESP_LOGE(TAG, "WakeNet frame buffer alloc failed: %u samples", (unsigned)s_frame_samples);
        s_wn->destroy(s_model_data);
        s_model_data = NULL;
        return ESP_ERR_NO_MEM;
    }

    s_frame_pos = 0;
    s_awake_until_ms = 0;
    s_ready = true;
    ESP_LOGI(TAG, "WakeNet ready model=%s wake_window=%dms chunk=%u samples",
             model_name, CONFIG_VOICE_NODE_WAKE_ACTIVE_MS, (unsigned)s_frame_samples);
    return ESP_OK;
}

bool wake_detector_ready(void)
{
    return s_ready;
}

bool wake_detector_feed(const int16_t *pcm, size_t samples)
{
    if (!s_ready || pcm == NULL || samples == 0) {
        return false;
    }

    bool detected = false;
    size_t offset = 0;
    while (offset < samples) {
        size_t remain = s_frame_samples - s_frame_pos;
        size_t copy = samples - offset;
        if (copy > remain) {
            copy = remain;
        }
        memcpy(&s_frame_buf[s_frame_pos], &pcm[offset], copy * sizeof(int16_t));
        s_frame_pos += copy;
        offset += copy;

        if (s_frame_pos == s_frame_samples) {
            wakenet_state_t state = s_wn->detect(s_model_data, s_frame_buf);
            s_frame_pos = 0;
            if (state == WAKENET_DETECTED) {
                s_awake_until_ms = now_ms() + CONFIG_VOICE_NODE_WAKE_ACTIVE_MS;
                ESP_LOGW(TAG, "WakeNet detected, upload enabled for %d ms",
                         CONFIG_VOICE_NODE_WAKE_ACTIVE_MS);
                detected = true;
            }
        }
    }
    return detected;
}

bool wake_detector_is_awake(void)
{
    return s_ready && now_ms() < s_awake_until_ms;
}

int64_t wake_detector_awake_until_ms(void)
{
    return s_awake_until_ms;
}

#else

esp_err_t wake_detector_init(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

bool wake_detector_ready(void)
{
    return false;
}

bool wake_detector_feed(const int16_t *pcm, size_t samples)
{
    (void)pcm;
    (void)samples;
    return false;
}

bool wake_detector_is_awake(void)
{
    return true;
}

int64_t wake_detector_awake_until_ms(void)
{
    return 0;
}

#endif

