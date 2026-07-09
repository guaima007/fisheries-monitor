// voice_spk.h — NS4168 I2S amplifier component (I2S1 TX)
// Custom PCB: BCLK=GPIO10, LRCK=GPIO9, DIN=GPIO11
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t voice_spk_init(uint32_t sample_rate);
esp_err_t voice_spk_write_pcm(const int16_t *buf, size_t samples, uint32_t timeout_ms);
esp_err_t voice_spk_enqueue_pcm(const void *data, size_t len, uint32_t timeout_ms);
size_t voice_spk_buffered_bytes(void);
bool voice_spk_is_playing(void);
esp_err_t voice_spk_flush(void);

#ifdef __cplusplus
}
#endif
