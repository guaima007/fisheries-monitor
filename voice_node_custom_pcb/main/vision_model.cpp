#include "vision_model.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "dl_image_define.hpp"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "fish_detect.hpp"

static const char *TAG = "vision_model";
static std::unique_ptr<FishDetect> s_detector;

extern "C" esp_err_t vision_model_init(void)
{
    if (s_detector) {
        return ESP_OK;
    }
    s_detector.reset(new (std::nothrow) FishDetect(FishDetect::ESPDET_PICO_224_224_FISH, true));
    if (!s_detector) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "ESP-DL fish detector ready");
    return ESP_OK;
}

extern "C" bool vision_model_is_available(void)
{
    return s_detector != nullptr;
}

static void clear_result(uint32_t frame_id, vision_model_result_t *out)
{
    if (out == nullptr) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->frame_id = frame_id;
    snprintf(out->risk_level, sizeof(out->risk_level), "unknown");
    snprintf(out->reason, sizeof(out->reason), "ESP-DL fish detector unavailable");
}

extern "C" esp_err_t vision_model_infer_rgb565(const uint8_t *rgb565,
                                                size_t len,
                                                int width,
                                                int height,
                                                uint32_t frame_id,
                                                vision_model_result_t *out)
{
    clear_result(frame_id, out);
    if (rgb565 == nullptr || out == nullptr || width <= 0 || height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (width > UINT16_MAX || height > UINT16_MAX) {
        snprintf(out->reason, sizeof(out->reason), "RGB565 frame dimension is too large");
        return ESP_ERR_INVALID_ARG;
    }
    if (len < static_cast<size_t>(width * height * 2)) {
        snprintf(out->reason, sizeof(out->reason), "RGB565 frame is too short");
        return ESP_ERR_INVALID_SIZE;
    }
    if (!s_detector) {
        ESP_RETURN_ON_ERROR(vision_model_init(), TAG, "model init failed");
    }

    dl::image::img_t img = {
        .data = const_cast<uint8_t *>(rgb565),
        .width = static_cast<uint16_t>(width),
        .height = static_cast<uint16_t>(height),
        .pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB565BE,
    };

    auto &results = s_detector->run(img);
    int count = 0;
    float best_score = 0.0f;
    for (const auto &res : results) {
        if (count >= VISION_MODEL_MAX_DETECTIONS) {
            break;
        }
        best_score = std::max(best_score, res.score);
        auto &det = out->detections[count];
        snprintf(det.class_name, sizeof(det.class_name), "fish");
        det.confidence = res.score;
        det.x = res.box[0];
        det.y = res.box[1];
        det.w = res.box[2] - res.box[0];
        det.h = res.box[3] - res.box[1];
        count++;
    }

    out->fish_count = count > 0 ? 1 : 0;
    if (count > 0) {
        snprintf(out->risk_level, sizeof(out->risk_level), "normal");
        snprintf(out->reason, sizeof(out->reason), "edge fallback: fish present score=%.2f", best_score);
    } else {
        snprintf(out->risk_level, sizeof(out->risk_level), "alarm");
        snprintf(out->reason, sizeof(out->reason), "edge fallback: no fish detected");
    }
    return ESP_OK;
}
