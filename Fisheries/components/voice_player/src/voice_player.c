#include "voice_player.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "audio_player.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/sdmmc_host.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

static const char *TAG = "voice_player";

#define VOICE_MOUNT_POINT "/sdcard"
#define VOICE_DIR VOICE_MOUNT_POINT "/voice"
#define VOICE_QUEUE_LEN 4
#define VOICE_ID_MAX_LEN 32

#define VOICE_I2S_NUM I2S_NUM_1
#define VOICE_I2S_BCLK GPIO_NUM_48
#define VOICE_I2S_MCLK GPIO_NUM_NC
#define VOICE_I2S_LRCLK GPIO_NUM_38
#define VOICE_I2S_DOUT GPIO_NUM_47
#define VOICE_I2S_DIN GPIO_NUM_NC

#define VOICE_SD_CLK GPIO_NUM_14
#define VOICE_SD_CMD GPIO_NUM_17
#define VOICE_SD_D0 GPIO_NUM_16

typedef struct {
    const char *id;
    const char *file_name;
    voice_prompt_t prompt;
} voice_prompt_entry_t;

typedef struct {
    char voice_id[VOICE_ID_MAX_LEN];
} voice_request_t;

static const voice_prompt_entry_t s_voice_prompts[] = {
    {"air_on_ok", "air_on_ok.mp3", VOICE_PROMPT_AIR_ON_OK},
    {"air_off_ok", "air_off_ok.mp3", VOICE_PROMPT_AIR_OFF_OK},
    {"water_on_ok", "water_on_ok.mp3", VOICE_PROMPT_WATER_ON_OK},
    {"water_off_ok", "water_off_ok.mp3", VOICE_PROMPT_WATER_OFF_OK},
    {"water_low_reject", "water_low_reject.mp3", VOICE_PROMPT_WATER_LOW_REJECT},
    {"low_oxygen_alarm", "low_oxygen_alarm.mp3", VOICE_PROMPT_LOW_OXYGEN_ALARM},
    {"no_alarm", "no_alarm.mp3", VOICE_PROMPT_NO_ALARM},
    {"has_alarm", "has_alarm.mp3", VOICE_PROMPT_HAS_ALARM},
    {"sensor_invalid", "sensor_invalid.mp3", VOICE_PROMPT_SENSOR_INVALID},
    {"ai_done", "ai_done.mp3", VOICE_PROMPT_AI_DONE},
};

static QueueHandle_t s_queue;
static i2s_chan_handle_t s_i2s_tx;
static bool s_initialized;
static bool s_sd_mounted;
static uint8_t s_volume_percent = 85;

static const i2s_std_gpio_config_t s_i2s_gpio_cfg = {
    .mclk = VOICE_I2S_MCLK,
    .bclk = VOICE_I2S_BCLK,
    .ws = VOICE_I2S_LRCLK,
    .dout = VOICE_I2S_DOUT,
    .din = VOICE_I2S_DIN,
    .invert_flags = {
        .mclk_inv = false,
        .bclk_inv = false,
        .ws_inv = false,
    },
};

static const voice_prompt_entry_t *find_prompt_by_id(const char *voice_id)
{
    if (voice_id == NULL || voice_id[0] == '\0') {
        return NULL;
    }

    for (size_t i = 0; i < sizeof(s_voice_prompts) / sizeof(s_voice_prompts[0]); i++) {
        if (strcmp(s_voice_prompts[i].id, voice_id) == 0) {
            return &s_voice_prompts[i];
        }
    }
    return NULL;
}

static const voice_prompt_entry_t *find_prompt_by_enum(voice_prompt_t prompt)
{
    for (size_t i = 0; i < sizeof(s_voice_prompts) / sizeof(s_voice_prompts[0]); i++) {
        if (s_voice_prompts[i].prompt == prompt) {
            return &s_voice_prompts[i];
        }
    }
    return NULL;
}

static esp_err_t mount_sd_card(void)
{
    if (s_sd_mounted) {
        return ESP_OK;
    }

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    sdmmc_card_t *card = NULL;

    slot_config.width = 1;
    slot_config.clk = VOICE_SD_CLK;
    slot_config.cmd = VOICE_SD_CMD;
    slot_config.d0 = VOICE_SD_D0;
    slot_config.d1 = GPIO_NUM_NC;
    slot_config.d2 = GPIO_NUM_NC;
    slot_config.d3 = GPIO_NUM_NC;
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t err = esp_vfs_fat_sdmmc_mount(VOICE_MOUNT_POINT, &host, &slot_config, &mount_config, &card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD card mount failed: %s; voice playback disabled until card is available", esp_err_to_name(err));
        return err;
    }

    s_sd_mounted = true;
    uint32_t size_mb = ((uint64_t)card->csd.capacity) * card->csd.sector_size / (1024 * 1024);
    ESP_LOGI(TAG, "SD card mounted at %s, size=%luMB", VOICE_MOUNT_POINT, (unsigned long)size_mb);
    return ESP_OK;
}

static esp_err_t i2s_reconfig_clk(uint32_t rate, uint32_t bits_cfg, i2s_slot_mode_t ch)
{
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG((i2s_data_bit_width_t)bits_cfg, ch),
        .gpio_cfg = s_i2s_gpio_cfg,
    };

    ESP_RETURN_ON_ERROR(i2s_channel_disable(s_i2s_tx), TAG, "disable i2s failed");
    ESP_RETURN_ON_ERROR(i2s_channel_reconfig_std_clock(s_i2s_tx, &std_cfg.clk_cfg), TAG, "i2s clock reconfig failed");
    ESP_RETURN_ON_ERROR(i2s_channel_reconfig_std_slot(s_i2s_tx, &std_cfg.slot_cfg), TAG, "i2s slot reconfig failed");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_i2s_tx), TAG, "enable i2s failed");
    return ESP_OK;
}

static esp_err_t i2s_write_scaled(void *audio_buffer, size_t len, size_t *bytes_written, uint32_t timeout_ms)
{
    int16_t *samples = (int16_t *)audio_buffer;
    size_t sample_count = len / sizeof(int16_t);
    float factor = s_volume_percent / 100.0f;

    for (size_t i = 0; i < sample_count; i++) {
        samples[i] = (int16_t)(samples[i] * factor);
    }

    return i2s_channel_write(s_i2s_tx, audio_buffer, len, bytes_written, timeout_ms);
}

static esp_err_t audio_mute(AUDIO_PLAYER_MUTE_SETTING setting)
{
    (void)setting;
    return ESP_OK;
}

static void audio_callback(audio_player_cb_ctx_t *ctx)
{
    if (ctx->audio_event == AUDIO_PLAYER_CALLBACK_EVENT_IDLE) {
        ESP_LOGD(TAG, "playback finished");
    } else if (ctx->audio_event == AUDIO_PLAYER_CALLBACK_EVENT_UNKNOWN_FILE_TYPE) {
        ESP_LOGW(TAG, "unknown audio file type");
    }
}

static esp_err_t init_i2s_audio(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(VOICE_I2S_NUM, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL), TAG, "new i2s channel failed");

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(44100),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = s_i2s_gpio_cfg,
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_i2s_tx, &std_cfg), TAG, "i2s std init failed");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_i2s_tx), TAG, "i2s enable failed");

    audio_player_config_t config = {
        .mute_fn = audio_mute,
        .write_fn = i2s_write_scaled,
        .clk_set_fn = i2s_reconfig_clk,
        .priority = 3,
        .coreID = 1,
    };
    ESP_RETURN_ON_ERROR(audio_player_new(config), TAG, "audio player init failed");
    ESP_RETURN_ON_ERROR(audio_player_callback_register(audio_callback, NULL), TAG, "audio callback register failed");
    ESP_LOGI(TAG, "PCM5101 I2S ready: BCLK=%d LRCLK=%d DOUT=%d", VOICE_I2S_BCLK, VOICE_I2S_LRCLK, VOICE_I2S_DOUT);
    return ESP_OK;
}

static void voice_task(void *arg)
{
    (void)arg;
    voice_request_t request;

    while (1) {
        if (xQueueReceive(s_queue, &request, portMAX_DELAY) != pdPASS) {
            continue;
        }

        const voice_prompt_entry_t *entry = find_prompt_by_id(request.voice_id);
        if (entry == NULL) {
            ESP_LOGW(TAG, "unknown voice id: %s", request.voice_id);
            continue;
        }

        if (!s_sd_mounted && mount_sd_card() != ESP_OK) {
            continue;
        }

        char path[96];
        snprintf(path, sizeof(path), "%s/%s", VOICE_DIR, entry->file_name);
        FILE *fp = fopen(path, "rb");
        if (fp == NULL) {
            ESP_LOGW(TAG, "voice file missing: %s, errno=%d", path, errno);
            continue;
        }

        esp_err_t err = audio_player_play(fp);
        if (err != ESP_OK) {
            fclose(fp);
            ESP_LOGW(TAG, "play %s failed: %s", entry->id, esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "playing voice_id=%s file=%s", entry->id, path);
    }
}

esp_err_t voice_player_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_queue = xQueueCreate(VOICE_QUEUE_LEN, sizeof(voice_request_t));
    ESP_RETURN_ON_FALSE(s_queue != NULL, ESP_ERR_NO_MEM, TAG, "voice queue create failed");

    esp_err_t audio_err = init_i2s_audio();
    if (audio_err != ESP_OK) {
        return audio_err;
    }

    esp_err_t sd_err = mount_sd_card();
    if (sd_err != ESP_OK) {
        ESP_LOGW(TAG, "voice player will retry SD mount when a prompt is requested");
    }

    BaseType_t ok = xTaskCreate(voice_task, "voice_player", 4096, NULL, 3, NULL);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "voice task create failed");

    s_initialized = true;
    ESP_LOGI(TAG, "voice player initialized, prompts directory=%s", VOICE_DIR);
    return ESP_OK;
}

esp_err_t voice_player_play(voice_prompt_t prompt)
{
    const voice_prompt_entry_t *entry = find_prompt_by_enum(prompt);
    if (entry == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return voice_player_play_id(entry->id);
}

esp_err_t voice_player_play_id(const char *voice_id)
{
    if (!s_initialized || s_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const voice_prompt_entry_t *entry = find_prompt_by_id(voice_id);
    if (entry == NULL) {
        ESP_LOGW(TAG, "reject unknown voice id: %s", voice_id != NULL ? voice_id : "(null)");
        return ESP_ERR_INVALID_ARG;
    }

    voice_request_t request = {0};
    strlcpy(request.voice_id, entry->id, sizeof(request.voice_id));

    if (xQueueSend(s_queue, &request, 0) != pdPASS) {
        voice_request_t dropped;
        (void)xQueueReceive(s_queue, &dropped, 0);
        ESP_LOGW(TAG, "voice queue full, dropped oldest voice_id=%s", dropped.voice_id);
        ESP_RETURN_ON_FALSE(xQueueSend(s_queue, &request, 0) == pdPASS, ESP_ERR_NO_MEM, TAG, "voice enqueue failed");
    }
    return ESP_OK;
}
