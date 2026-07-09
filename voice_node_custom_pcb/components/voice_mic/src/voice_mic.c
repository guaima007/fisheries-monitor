// voice_mic.c — INMP441 MEMS microphone (I2S0 RX)
// Custom PCB pinout: SCK=GPIO12, DIN=GPIO13, WS=GPIO14

#include "voice_mic.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include <stdint.h>

#ifndef CONFIG_VOICE_NODE_MIC_SHIFT
#define CONFIG_VOICE_NODE_MIC_SHIFT 8
#endif
#ifndef CONFIG_VOICE_NODE_MIC_GAIN_Q8
#define CONFIG_VOICE_NODE_MIC_GAIN_Q8 4096
#endif

static const char *TAG = "voice_mic";

#define MIC_I2S_PORT  I2S_NUM_0
#define MIC_BCLK      GPIO_NUM_12
#define MIC_WS        GPIO_NUM_14
#define MIC_DIN       GPIO_NUM_13
#define MIC_TMP_SAMPLES 512

static i2s_chan_handle_t s_rx_chan;
static int32_t *s_tmp_buf;
static voice_mic_stats_t s_last_stats;

static int16_t convert_sample(int32_t raw, uint32_t *clipped_samples)
{
    int32_t sample = raw >> CONFIG_VOICE_NODE_MIC_SHIFT;
    sample = (sample * CONFIG_VOICE_NODE_MIC_GAIN_Q8) >> 8;
    if (sample > INT16_MAX) {
        sample = INT16_MAX;
        if (clipped_samples) (*clipped_samples)++;
    }
    if (sample < INT16_MIN) {
        sample = INT16_MIN;
        if (clipped_samples) (*clipped_samples)++;
    }
    return (int16_t)sample;
}

static int32_t abs_i32_saturating(int32_t value)
{
    if (value >= 0) return value;
    return value == INT32_MIN ? INT32_MAX : -value;
}

esp_err_t voice_mic_init(uint32_t sample_rate)
{
    ESP_RETURN_ON_FALSE(sample_rate > 0, ESP_ERR_INVALID_ARG, TAG, "sample_rate=0");

    s_tmp_buf = heap_caps_malloc(MIC_TMP_SAMPLES * sizeof(int32_t), MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    ESP_RETURN_ON_FALSE(s_tmp_buf != NULL, ESP_ERR_NO_MEM, TAG, "tmp buffer alloc failed");

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(MIC_I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = false;
    esp_err_t err = i2s_new_channel(&chan_cfg, NULL, &s_rx_chan);
    ESP_RETURN_ON_ERROR(err, TAG, "i2s_new_channel");

    i2s_std_gpio_config_t gpio_cfg = {
        .mclk = GPIO_NUM_NC,
        .bclk = MIC_BCLK,
        .ws   = MIC_WS,
        .dout = GPIO_NUM_NC,
        .din  = MIC_DIN,
        .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
    };

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = gpio_cfg,
    };
#ifdef CONFIG_VOICE_NODE_MIC_SLOT_RIGHT
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_RIGHT;
#else
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
#endif

    err = i2s_channel_init_std_mode(s_rx_chan, &std_cfg);
    ESP_RETURN_ON_ERROR(err, TAG, "i2s_channel_init_std_mode");

    err = i2s_channel_enable(s_rx_chan);
    ESP_RETURN_ON_ERROR(err, TAG, "i2s_channel_enable");

    ESP_LOGI(TAG, "INMP441 ready: rate=%lu bclk=%d ws=%d din=%d shift=%d gain_q8=%d slot=%s",
             (unsigned long)sample_rate, MIC_BCLK, MIC_WS, MIC_DIN,
             CONFIG_VOICE_NODE_MIC_SHIFT,
             CONFIG_VOICE_NODE_MIC_GAIN_Q8,
#ifdef CONFIG_VOICE_NODE_MIC_SLOT_RIGHT
             "right"
#else
             "left"
#endif
    );
    return ESP_OK;
}

esp_err_t voice_mic_read(int16_t *buf, size_t samples, size_t *samples_read, uint32_t timeout_ms)
{
    if (s_rx_chan == NULL || buf == NULL || samples == 0) return ESP_ERR_INVALID_STATE;

    size_t produced = 0;
    int64_t raw_sum_abs = 0;
    int64_t pcm_sum_abs = 0;
    int32_t raw_peak_abs = 0;
    int32_t pcm_peak_abs = 0;
    uint32_t clipped_samples = 0;

    while (produced < samples) {
        size_t chunk = samples - produced;
        if (chunk > MIC_TMP_SAMPLES) chunk = MIC_TMP_SAMPLES;

        size_t got_bytes = 0;
        esp_err_t err = i2s_channel_read(s_rx_chan, s_tmp_buf, chunk * sizeof(int32_t),
                                         &got_bytes, pdMS_TO_TICKS(timeout_ms));
        if (err != ESP_OK) {
            if (samples_read) *samples_read = produced;
            return produced > 0 ? ESP_OK : err;
        }

        size_t got = got_bytes / sizeof(int32_t);
        for (size_t i = 0; i < got; i++) {
            int32_t raw_abs = abs_i32_saturating(s_tmp_buf[i]);
            if (raw_abs > raw_peak_abs) raw_peak_abs = raw_abs;
            raw_sum_abs += raw_abs;

            int16_t pcm = convert_sample(s_tmp_buf[i], &clipped_samples);
            int32_t pcm_abs = pcm < 0 ? -(int32_t)pcm : (int32_t)pcm;
            if (pcm_abs > pcm_peak_abs) pcm_peak_abs = pcm_abs;
            pcm_sum_abs += pcm_abs;

            buf[produced + i] = pcm;
        }
        produced += got;
        if (got < chunk) break;
    }

    if (produced > 0) {
        s_last_stats.raw_avg_abs = (int32_t)(raw_sum_abs / (int64_t)produced);
        s_last_stats.raw_peak_abs = raw_peak_abs;
        s_last_stats.pcm_avg_abs = (int32_t)(pcm_sum_abs / (int64_t)produced);
        s_last_stats.pcm_peak_abs = pcm_peak_abs;
        s_last_stats.clipped_samples = clipped_samples;
    }

    if (samples_read) *samples_read = produced;
    return produced > 0 ? ESP_OK : ESP_ERR_TIMEOUT;
}

void voice_mic_get_last_stats(voice_mic_stats_t *stats)
{
    if (stats == NULL) return;
    *stats = s_last_stats;
}
