// voice_spk.c — NS4168 I2S Class-D amplifier (I2S1 TX)
// Custom PCB pinout: BCLK=GPIO10, LRCK=GPIO9, DIN=GPIO11
// NS4168 is pin-compatible with MAX98357A

#include "voice_spk.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#ifndef CONFIG_VOICE_NODE_SPK_QUEUE_BYTES
#define CONFIG_VOICE_NODE_SPK_QUEUE_BYTES 16384
#endif
#ifndef CONFIG_VOICE_NODE_SPK_WRITE_TIMEOUT_MS
#define CONFIG_VOICE_NODE_SPK_WRITE_TIMEOUT_MS 250
#endif
#ifndef CONFIG_VOICE_NODE_SPK_USE_I2S0
#define CONFIG_VOICE_NODE_SPK_USE_I2S0 0
#endif
#ifndef CONFIG_VOICE_NODE_SPK_STEREO_DUPLICATE
#define CONFIG_VOICE_NODE_SPK_STEREO_DUPLICATE 0
#endif
#ifndef CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS
#define CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS 300
#endif

static const char *TAG = "voice_spk";

#if CONFIG_VOICE_NODE_SPK_USE_I2S0
#define SPK_I2S_PORT  I2S_NUM_0
#else
#define SPK_I2S_PORT  I2S_NUM_1
#endif
#define SPK_BCLK      GPIO_NUM_10
#define SPK_LRC       GPIO_NUM_9
#define SPK_DIN       GPIO_NUM_11
#define SPK_STEREO_TMP_MONO_SAMPLES 240

static i2s_chan_handle_t s_tx_chan;
static StreamBufferHandle_t s_pcm_stream;
static TaskHandle_t s_play_task;
static volatile int64_t s_last_audio_ms;

static esp_err_t spk_write_all(const void *data, size_t len, uint32_t timeout_ms)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t total_written = 0;
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);

    while (total_written < len) {
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = now < deadline ? deadline - now : 0;
        if (wait == 0) {
            return ESP_ERR_TIMEOUT;
        }

        size_t written = 0;
        esp_err_t err = i2s_channel_write(s_tx_chan,
                                          p + total_written,
                                          len - total_written,
                                          &written,
                                          wait);
        total_written += written;
        s_last_audio_ms = esp_timer_get_time() / 1000;
        if (err != ESP_OK && written == 0) {
            ESP_LOGW(TAG, "i2s write err=%s written=%u/%u",
                     esp_err_to_name(err),
                     (unsigned)total_written,
                     (unsigned)len);
            return err;
        }
    }
    return ESP_OK;
}

static esp_err_t spk_write_mono_pcm16(const void *data, size_t len, uint32_t timeout_ms)
{
#if CONFIG_VOICE_NODE_SPK_STEREO_DUPLICATE
    const int16_t *mono = (const int16_t *)data;
    size_t mono_samples = len / sizeof(int16_t);
    int16_t stereo[SPK_STEREO_TMP_MONO_SAMPLES * 2];
    size_t offset = 0;

    while (offset < mono_samples) {
        size_t count = mono_samples - offset;
        if (count > SPK_STEREO_TMP_MONO_SAMPLES) {
            count = SPK_STEREO_TMP_MONO_SAMPLES;
        }
        for (size_t i = 0; i < count; i++) {
            int16_t sample = mono[offset + i];
            stereo[i * 2] = sample;
            stereo[i * 2 + 1] = sample;
        }
        esp_err_t err = spk_write_all(stereo, count * 2 * sizeof(int16_t), timeout_ms);
        if (err != ESP_OK) {
            return err;
        }
        offset += count;
    }
    return ESP_OK;
#else
    return spk_write_all(data, len, timeout_ms);
#endif
}

static void spk_task(void *arg)
{
    (void)arg;
    uint8_t buf[960]; // 24kHz/16-bit/mono 20ms
    uint32_t chunks_played = 0;
    while (true) {
        size_t got = xStreamBufferReceive(s_pcm_stream, buf, sizeof(buf), pdMS_TO_TICKS(50));
        if (got == 0) continue;
        esp_err_t err = spk_write_mono_pcm16(buf, got, CONFIG_VOICE_NODE_SPK_WRITE_TIMEOUT_MS);
        chunks_played++;
        if (err == ESP_OK) {
            if (chunks_played == 1 || (chunks_played % 50) == 0) {
                ESP_LOGI(TAG, "i2s played chunk=%lu bytes=%u",
                         (unsigned long)chunks_played,
                         (unsigned)got);
            }
        } else {
            ESP_LOGW(TAG, "i2s play chunk failed: %s len=%u",
                     esp_err_to_name(err),
                     (unsigned)got);
        }
    }
}

esp_err_t voice_spk_init(uint32_t sample_rate)
{
    ESP_RETURN_ON_FALSE(sample_rate > 0, ESP_ERR_INVALID_ARG, TAG, "sample_rate=0");

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(SPK_I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    esp_err_t err = i2s_new_channel(&chan_cfg, &s_tx_chan, NULL);
    ESP_RETURN_ON_ERROR(err, TAG, "i2s_new_channel");

    i2s_std_gpio_config_t gpio_cfg = {
        .mclk = GPIO_NUM_NC,
        .bclk = SPK_BCLK,
        .ws   = SPK_LRC,
        .dout = SPK_DIN,
        .din  = GPIO_NUM_NC,
        .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
    };

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
#if CONFIG_VOICE_NODE_SPK_STEREO_DUPLICATE
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
#else
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
#endif
        .gpio_cfg = gpio_cfg,
    };
#if CONFIG_VOICE_NODE_SPK_STEREO_DUPLICATE
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
#else
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
#endif

    err = i2s_channel_init_std_mode(s_tx_chan, &std_cfg);
    ESP_RETURN_ON_ERROR(err, TAG, "i2s_channel_init_std_mode");

    err = i2s_channel_enable(s_tx_chan);
    ESP_RETURN_ON_ERROR(err, TAG, "i2s_channel_enable");

    s_pcm_stream = xStreamBufferCreate(CONFIG_VOICE_NODE_SPK_QUEUE_BYTES, 2);
    ESP_RETURN_ON_FALSE(s_pcm_stream != NULL, ESP_ERR_NO_MEM, TAG, "stream buffer create failed");

    BaseType_t ok = xTaskCreate(spk_task, "spk", 4096, NULL, 6, &s_play_task);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "spk task create failed");

    ESP_LOGI(TAG, "NS4168 ready: rate=%lu port=%d bclk=%d lrc=%d din=%d queue=%d stereo_dup=%d",
             (unsigned long)sample_rate, SPK_I2S_PORT, SPK_BCLK, SPK_LRC, SPK_DIN,
             CONFIG_VOICE_NODE_SPK_QUEUE_BYTES,
             CONFIG_VOICE_NODE_SPK_STEREO_DUPLICATE ? 1 : 0);
    return ESP_OK;
}

esp_err_t voice_spk_write_pcm(const int16_t *buf, size_t samples, uint32_t timeout_ms)
{
    if (s_tx_chan == NULL || buf == NULL || samples == 0) return ESP_ERR_INVALID_STATE;
    size_t want_bytes = samples * sizeof(int16_t);
    return spk_write_mono_pcm16(buf, want_bytes, timeout_ms);
}

esp_err_t voice_spk_enqueue_pcm(const void *data, size_t len, uint32_t timeout_ms)
{
    if (s_pcm_stream == NULL || data == NULL || len == 0) return ESP_ERR_INVALID_STATE;
    size_t sent = xStreamBufferSend(s_pcm_stream, data, len, pdMS_TO_TICKS(timeout_ms));
    if (sent != len) {
        s_last_audio_ms = esp_timer_get_time() / 1000;
        return ESP_ERR_TIMEOUT;
    }
    s_last_audio_ms = esp_timer_get_time() / 1000;
    return ESP_OK;
}

size_t voice_spk_buffered_bytes(void)
{
    if (s_pcm_stream == NULL) return 0;
    return xStreamBufferBytesAvailable(s_pcm_stream);
}

bool voice_spk_is_playing(void)
{
    if (s_pcm_stream == NULL) return false;
    int64_t now = esp_timer_get_time() / 1000;
    return xStreamBufferBytesAvailable(s_pcm_stream) > 0 ||
           (s_last_audio_ms > 0 && now - s_last_audio_ms < CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS);
}

esp_err_t voice_spk_flush(void)
{
    if (s_pcm_stream == NULL) return ESP_ERR_INVALID_STATE;
    xStreamBufferReset(s_pcm_stream);
    return ESP_OK;
}
