// voice_mic.h — INMP441 MEMS microphone component (I2S0 RX)
// Custom PCB: SCK=GPIO12, WS=GPIO13, DIN=GPIO14
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t raw_avg_abs;
    int32_t raw_peak_abs;
    int32_t pcm_avg_abs;
    int32_t pcm_peak_abs;
    uint32_t clipped_samples;
} voice_mic_stats_t;

esp_err_t voice_mic_init(uint32_t sample_rate);
esp_err_t voice_mic_read(int16_t *buf, size_t samples, size_t *samples_read, uint32_t timeout_ms);
void voice_mic_get_last_stats(voice_mic_stats_t *stats);

#ifdef __cplusplus
}
#endif
