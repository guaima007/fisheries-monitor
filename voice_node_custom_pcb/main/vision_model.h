#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VISION_MODEL_MAX_DETECTIONS 5

typedef struct {
    char class_name[24];
    float confidence;
    int x;
    int y;
    int w;
    int h;
} vision_model_detection_t;

typedef struct {
    uint32_t frame_id;
    int fish_count;
    char risk_level[12];
    char reason[64];
    vision_model_detection_t detections[VISION_MODEL_MAX_DETECTIONS];
} vision_model_result_t;

esp_err_t vision_model_init(void);
bool vision_model_is_available(void);
esp_err_t vision_model_infer_rgb565(const uint8_t *rgb565,
                                    size_t len,
                                    int width,
                                    int height,
                                    uint32_t frame_id,
                                    vision_model_result_t *out);

#ifdef __cplusplus
}
#endif
