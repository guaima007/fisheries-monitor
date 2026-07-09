// main.c — Custom PCB Voice Node (ESP32-S3-WROOM-1-N16R8)
//
// Hardware:
//   INMP441 mic   → I2S0 RX  (GPIO12/13/14)
//   NS4168 amp    → I2S1 TX  (GPIO10/9/11)
//   DVP camera (OV5640/OV2640) -> 8-bit parallel
//   WS2812 LED    → (unused)
//
// Firmware:
//   INMP441 → WebSocket PCM → PC voice_gateway.py
//   PC TTS  → WebSocket PCM → NS4168 speaker

#include <string.h>
#include <stdbool.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#ifndef CONFIG_OLED_DISPLAY_ENABLE
#define CONFIG_OLED_DISPLAY_ENABLE 1
#endif

#include "voice_mic.h"
#include "voice_spk.h"
#include "voice_ws.h"
#include "wake_detector.h"
#include "vision_node.h"
#if CONFIG_OLED_DISPLAY_ENABLE
#include "oled_display.h"
#endif

#ifndef CONFIG_VOICE_NODE_WIFI_SSID
#define CONFIG_VOICE_NODE_WIFI_SSID   ""
#endif
#ifndef CONFIG_VOICE_NODE_WIFI_PASSWORD
#define CONFIG_VOICE_NODE_WIFI_PASSWORD ""
#endif
#ifndef CONFIG_VOICE_NODE_GATEWAY_URI
#define CONFIG_VOICE_NODE_GATEWAY_URI  "ws://192.168.1.10:8765/audio"
#endif
#ifndef CONFIG_VOICE_NODE_PCM_CHUNK_MS
#define CONFIG_VOICE_NODE_PCM_CHUNK_MS 20
#endif
#ifndef CONFIG_VOICE_NODE_SAMPLE_RATE
#define CONFIG_VOICE_NODE_SAMPLE_RATE  16000
#endif
#ifndef CONFIG_VOICE_NODE_WAKE_ENABLE
#define CONFIG_VOICE_NODE_WAKE_ENABLE 0
#endif
#ifndef CONFIG_VOICE_NODE_WAKE_FAIL_OPEN
#define CONFIG_VOICE_NODE_WAKE_FAIL_OPEN 1
#endif
#ifndef CONFIG_VOICE_NODE_SPK_SAMPLE_RATE
#define CONFIG_VOICE_NODE_SPK_SAMPLE_RATE 24000
#endif
#ifndef CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS
#define CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS 250
#endif
#ifndef CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS
#define CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS 800
#endif
#ifndef CONFIG_VOICE_NODE_PLAYBACK_START_SUPPRESS_MS
#define CONFIG_VOICE_NODE_PLAYBACK_START_SUPPRESS_MS 20000
#endif
#ifndef CONFIG_VOICE_NODE_SPK_ENABLE
#define CONFIG_VOICE_NODE_SPK_ENABLE 0
#endif
#ifndef CONFIG_VOICE_NODE_SPK_TEST_ON_BOOT
#define CONFIG_VOICE_NODE_SPK_TEST_ON_BOOT 0
#endif
#ifndef CONFIG_VOICE_NODE_SPK_ONLY_TEST
#define CONFIG_VOICE_NODE_SPK_ONLY_TEST 0
#endif
#ifndef CONFIG_VOICE_NODE_SPK_ENQUEUE_TIMEOUT_MS
#define CONFIG_VOICE_NODE_SPK_ENQUEUE_TIMEOUT_MS 80
#endif
#ifndef CONFIG_VISION_NODE_ENABLE
#define CONFIG_VISION_NODE_ENABLE 0
#endif
#ifndef CONFIG_VISION_NODE_START_ON_BOOT
#define CONFIG_VISION_NODE_START_ON_BOOT 0
#endif
#ifndef CONFIG_VISION_NODE_ENABLE_VOICE
#define CONFIG_VISION_NODE_ENABLE_VOICE 0
#endif
static const char *TAG = "voice_node";

#define WIFI_CONNECTED_BIT  BIT0
#define WIFI_FAIL_BIT       BIT1
#define MAX_WIFI_RETRY      5

static EventGroupHandle_t s_wifi_events;
static int s_wifi_retry = 0;
static bool s_wifi_ready = false;
static volatile bool s_vision_started;
static TaskHandle_t s_vision_start_task;
static TaskHandle_t s_vision_stop_task;
#if CONFIG_VOICE_NODE_SPK_ENABLE
static bool s_speaker_initialized;
static volatile int64_t s_gateway_playback_until_ms;
static volatile bool s_call_mode;
#endif

static void print_boot_banner(void)
{
    ESP_LOGI(TAG, "========================================================================");
    ESP_LOGI(TAG, "9th AI for Design & Design for AI!");
    ESP_LOGI(TAG, "Fisheries Smart RAS Monitor - Custom Voice/Vision Node");
    ESP_LOGI(TAG, "ESP32-S3-WROOM-1-N16R8 | INMP441 + NS4168 + OV camera");
    ESP_LOGI(TAG, "========================================================================");
}

#if CONFIG_VOICE_NODE_SPK_ENABLE && (CONFIG_VOICE_NODE_SPK_TEST_ON_BOOT || CONFIG_VOICE_NODE_SPK_ONLY_TEST)
static void play_boot_test_tone(void)
{
    const int sample_rate = CONFIG_VOICE_NODE_SPK_SAMPLE_RATE;
    const int freqs_hz[] = { 520, 780, 1160 };
    const int duration_ms = 70;
    const int gap_ms = 45;
    const int amplitude = 3200;
    const int chunk_samples = 480;
    int16_t samples[chunk_samples];

    ESP_LOGI(TAG, "speaker test tone start: 3 startup beeps %d ms amp=%d", duration_ms, amplitude);
    vTaskDelay(pdMS_TO_TICKS(80));
    for (size_t beep = 0; beep < sizeof(freqs_hz) / sizeof(freqs_hz[0]); beep++) {
        const int total_samples = (sample_rate * duration_ms) / 1000;
        const int half_period = sample_rate / (freqs_hz[beep] * 2);
        for (int offset = 0; offset < total_samples; offset += chunk_samples) {
            int count = total_samples - offset;
            if (count > chunk_samples) {
                count = chunk_samples;
            }
            for (int i = 0; i < count; i++) {
                int phase = ((offset + i) / half_period) & 1;
                samples[i] = phase ? amplitude : -amplitude;
            }
            esp_err_t err = voice_spk_write_pcm(samples, count, 1000);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "speaker test tone write failed: %s", esp_err_to_name(err));
                break;
            }
        }
        if (beep + 1 < sizeof(freqs_hz) / sizeof(freqs_hz[0])) {
            vTaskDelay(pdMS_TO_TICKS(gap_ms));
        }
    }
    ESP_LOGI(TAG, "speaker test tone end");
}
#endif

#if CONFIG_VOICE_NODE_SPK_ENABLE
static esp_err_t init_speaker_once(void)
{
    if (s_speaker_initialized) {
        return ESP_OK;
    }
    esp_err_t err = voice_spk_init(CONFIG_VOICE_NODE_SPK_SAMPLE_RATE);
    if (err == ESP_OK) {
        s_speaker_initialized = true;
    }
    return err;
}

static void play_control_beep(void)
{
    if (init_speaker_once() != ESP_OK) {
        return;
    }

    const int sample_rate = CONFIG_VOICE_NODE_SPK_SAMPLE_RATE;
    const int freq_hz = 1200;
    const int duration_ms = 55;
    const int amplitude = 3000;
    const int chunk_samples = 240;
    int16_t samples[chunk_samples];
    const int total_samples = (sample_rate * duration_ms) / 1000;
    const int half_period = sample_rate / (freq_hz * 2);

    s_gateway_playback_until_ms = esp_timer_get_time() / 1000 + 250;
    for (int offset = 0; offset < total_samples; offset += chunk_samples) {
        int count = total_samples - offset;
        if (count > chunk_samples) {
            count = chunk_samples;
        }
        for (int i = 0; i < count; i++) {
            int phase = ((offset + i) / half_period) & 1;
            samples[i] = phase ? amplitude : -amplitude;
        }
        esp_err_t err = voice_spk_write_pcm(samples, count, 100);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "control beep failed: %s", esp_err_to_name(err));
            break;
        }
    }
}
#endif

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *evt = (wifi_event_sta_disconnected_t *)data;
        s_wifi_ready = false;
        if (s_wifi_retry < MAX_WIFI_RETRY) {
            s_wifi_retry++;
            ESP_LOGW(TAG, "wifi disconnect reason=%d, retry %d/%d", evt ? evt->reason : -1,
                     s_wifi_retry, MAX_WIFI_RETRY);
            esp_wifi_connect();
        } else {
            ESP_LOGE(TAG, "wifi connect failed after %d retries", MAX_WIFI_RETRY);
            s_wifi_retry = 0;
            xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *evt = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "got ip " IPSTR, IP2STR(&evt->ip_info.ip));
        s_wifi_ready = true;
        s_wifi_retry = 0;
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

static void wifi_start(void)
{
    s_wifi_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_create_default_wifi_sta() == NULL ? ESP_FAIL : ESP_OK);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                        &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                        &wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_cfg = { 0 };
    strlcpy((char *)wifi_cfg.sta.ssid, CONFIG_VOICE_NODE_WIFI_SSID, sizeof(wifi_cfg.sta.ssid));
    strlcpy((char *)wifi_cfg.sta.password, CONFIG_VOICE_NODE_WIFI_PASSWORD, sizeof(wifi_cfg.sta.password));
    wifi_cfg.sta.threshold.authmode = strlen(CONFIG_VOICE_NODE_WIFI_PASSWORD) == 0 ?
                                      WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    ESP_LOGI(TAG, "wifi connecting to %s ...", CONFIG_VOICE_NODE_WIFI_SSID[0] ? CONFIG_VOICE_NODE_WIFI_SSID : "<empty>");

    EventBits_t bits = xEventGroupWaitBits(s_wifi_events,
                                           WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, portMAX_DELAY);
    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "wifi connected");
    } else {
        ESP_LOGW(TAG, "wifi initial connect failed; will retry in background");
    }
    xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
}

#if CONFIG_VOICE_NODE_SPK_ENABLE
static void on_downstream_pcm(const void *data, size_t len)
{
    static uint32_t s_downlink_chunks;
    static uint32_t s_downlink_bytes;
    static uint32_t s_call_flushes;

    if (len < 2) return;
    if (s_call_mode) {
        size_t buffered = voice_spk_buffered_bytes();
        if (buffered > 2880) {
            voice_spk_flush();
            s_call_flushes++;
        }
    }
    esp_err_t err = voice_spk_enqueue_pcm(data, len, s_call_mode ? 0 : CONFIG_VOICE_NODE_SPK_ENQUEUE_TIMEOUT_MS);
    s_downlink_chunks++;
    s_downlink_bytes += len;
    if (s_downlink_chunks == 1 || (s_downlink_chunks % 50) == 0 || err != ESP_OK) {
        ESP_LOGI(TAG, "downlink pcm chunk=%lu bytes=%u total=%lu enqueue=%s call=%d flush=%lu buffered=%u",
                 (unsigned long)s_downlink_chunks,
                 (unsigned)len,
                 (unsigned long)s_downlink_bytes,
                 esp_err_to_name(err),
                 s_call_mode ? 1 : 0,
                 (unsigned long)s_call_flushes,
                 (unsigned)voice_spk_buffered_bytes());
    }
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "spk enqueue err=%s len=%u", esp_err_to_name(err), (unsigned)len);
    }
}
#endif

static bool text_has(const char *data, size_t len, const char *needle)
{
    size_t needle_len = strlen(needle);
    if (needle_len == 0 || len < needle_len) return false;
    for (size_t i = 0; i + needle_len <= len; i++) {
        if (memcmp(data + i, needle, needle_len) == 0) return true;
    }
    return false;
}

static void monitor_start_task(void *arg)
{
    (void)arg;
#if CONFIG_VISION_NODE_ENABLE
    ESP_LOGW(TAG, "voice command requested monitor start");
    esp_err_t err = vision_node_start();
    if (err == ESP_OK) {
        s_vision_started = true;
        ESP_LOGW(TAG, "monitor started: camera/video priority active");
        (void)voice_ws_send_text("{\"type\":\"monitor_status\",\"enabled\":true}", CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
    } else {
        ESP_LOGE(TAG, "monitor start failed: %s", esp_err_to_name(err));
        (void)voice_ws_send_text("{\"type\":\"monitor_status\",\"enabled\":false}", CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
    }
#else
    ESP_LOGW(TAG, "monitor start ignored: VISION_NODE_ENABLE is disabled");
    (void)voice_ws_send_text("{\"type\":\"monitor_status\",\"enabled\":false,\"reason\":\"vision_disabled\"}", CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
#endif
    s_vision_start_task = NULL;
    vTaskDelete(NULL);
}

static void monitor_stop_task(void *arg)
{
    (void)arg;
#if CONFIG_VISION_NODE_ENABLE
    ESP_LOGW(TAG, "voice command requested monitor stop");
    esp_err_t err = vision_node_stop();
    if (err == ESP_OK) {
        s_vision_started = false;
        ESP_LOGW(TAG, "monitor stopped: camera/video released");
        (void)voice_ws_send_text("{\"type\":\"monitor_status\",\"enabled\":false}", CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
    } else {
        ESP_LOGE(TAG, "monitor stop failed: %s", esp_err_to_name(err));
        (void)voice_ws_send_text("{\"type\":\"monitor_status\",\"enabled\":true,\"reason\":\"stop_failed\"}", CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
    }
#else
    ESP_LOGW(TAG, "monitor stop ignored: VISION_NODE_ENABLE is disabled");
    (void)voice_ws_send_text("{\"type\":\"monitor_status\",\"enabled\":false,\"reason\":\"vision_disabled\"}", CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
#endif
    s_vision_stop_task = NULL;
    vTaskDelete(NULL);
}

static void request_monitor_start(void)
{
    if (s_vision_started) {
        ESP_LOGI(TAG, "monitor already started");
        (void)voice_ws_send_text("{\"type\":\"monitor_status\",\"enabled\":true,\"reason\":\"already_started\"}", CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
        return;
    }
    if (s_vision_start_task != NULL) {
        ESP_LOGI(TAG, "monitor start already in progress");
        return;
    }
    if (s_vision_stop_task != NULL) {
        ESP_LOGI(TAG, "monitor stop in progress; start ignored");
        return;
    }
    BaseType_t ok = xTaskCreate(monitor_start_task, "monitor_start", 6144, NULL, 6, &s_vision_start_task);
    if (ok != pdPASS) {
        s_vision_start_task = NULL;
        ESP_LOGE(TAG, "monitor start task create failed");
    }
}

static void request_monitor_stop(void)
{
    if (!s_vision_started && !vision_node_is_running()) {
        ESP_LOGI(TAG, "monitor already stopped");
        (void)voice_ws_send_text("{\"type\":\"monitor_status\",\"enabled\":false,\"reason\":\"already_stopped\"}", CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
        return;
    }
    if (s_vision_stop_task != NULL) {
        ESP_LOGI(TAG, "monitor stop already in progress");
        return;
    }
    if (s_vision_start_task != NULL) {
        ESP_LOGI(TAG, "monitor start in progress; stop ignored");
        return;
    }
    BaseType_t ok = xTaskCreate(monitor_stop_task, "monitor_stop", 6144, NULL, 6, &s_vision_stop_task);
    if (ok != pdPASS) {
        s_vision_stop_task = NULL;
        ESP_LOGE(TAG, "monitor stop task create failed");
    }
}

static void on_ws_text(const char *data, size_t len)
{
    if (len == 0) return;
#if CONFIG_OLED_DISPLAY_ENABLE
    if (text_has(data, len, "oled_status")) {
        if (text_has(data, len, "listening")) {
            oled_display_show_listening();
        } else if (text_has(data, len, "recognized")) {
            oled_display_show_recognized();
        } else if (text_has(data, len, "command_sent")) {
            oled_display_show_command_sent();
        } else if (text_has(data, len, "water_on_ok")) {
            oled_display_show_water_on_ok();
        } else if (text_has(data, len, "water_off_ok")) {
            oled_display_show_water_off_ok();
        } else if (text_has(data, len, "air_on_ok")) {
            oled_display_show_air_on_ok();
        } else if (text_has(data, len, "air_off_ok")) {
            oled_display_show_air_off_ok();
        } else if (text_has(data, len, "protected")) {
            oled_display_show_protected();
        } else if (text_has(data, len, "failed")) {
            oled_display_show_failed();
        } else if (text_has(data, len, "monitor_on")) {
            oled_display_show_monitor_on();
        } else if (text_has(data, len, "monitor_off")) {
            oled_display_show_monitor_off();
        } else if (text_has(data, len, "ai_reply")) {
            oled_display_show_ai_reply();
        } else if (text_has(data, len, "ready")) {
            oled_display_show_ready();
        }
        return;
    }
#endif
    if (text_has(data, len, "monitor_control") &&
        (text_has(data, len, "vision_start") || text_has(data, len, "open_monitor"))) {
        request_monitor_start();
        return;
    }
    if (text_has(data, len, "monitor_control") &&
        (text_has(data, len, "vision_stop") || text_has(data, len, "close_monitor"))) {
        request_monitor_stop();
        return;
    }
#if CONFIG_VOICE_NODE_SPK_ENABLE
    if (text_has(data, len, "beep")) {
        play_control_beep();
        ESP_LOGI(TAG, "gateway beep");
    } else if (text_has(data, len, "call_start")) {
        s_call_mode = true;
        voice_spk_flush();
        s_gateway_playback_until_ms = esp_timer_get_time() / 1000 + CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS;
        ESP_LOGI(TAG, "gateway call_start low-latency mode");
    } else if (text_has(data, len, "call_end")) {
        s_call_mode = false;
        voice_spk_flush();
        s_gateway_playback_until_ms = esp_timer_get_time() / 1000 + CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS;
        ESP_LOGI(TAG, "gateway call_end");
    } else if (text_has(data, len, "query_start")) {
        s_gateway_playback_until_ms = esp_timer_get_time() / 1000 + CONFIG_VOICE_NODE_PLAYBACK_START_SUPPRESS_MS;
        ESP_LOGI(TAG, "gateway query_start suppress_ms=%d", CONFIG_VOICE_NODE_PLAYBACK_START_SUPPRESS_MS);
    } else if (text_has(data, len, "playback_start")) {
        s_gateway_playback_until_ms = esp_timer_get_time() / 1000 + CONFIG_VOICE_NODE_PLAYBACK_START_SUPPRESS_MS;
        ESP_LOGI(TAG, "gateway playback_start suppress_ms=%d", CONFIG_VOICE_NODE_PLAYBACK_START_SUPPRESS_MS);
    } else if (text_has(data, len, "playback_end")) {
        s_gateway_playback_until_ms = esp_timer_get_time() / 1000 + CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS;
        ESP_LOGI(TAG, "gateway playback_end suppress_ms=%d", CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS);
    }
#endif
}

static bool should_suppress_mic(void)
{
#if CONFIG_VOICE_NODE_SPK_ENABLE
    int64_t now = esp_timer_get_time() / 1000;
    return voice_spk_is_playing() || now < s_gateway_playback_until_ms;
#else
    return false;
#endif
}

static void stream_task(void *arg)
{
    (void)arg;

    const uint32_t sample_rate = CONFIG_VOICE_NODE_SAMPLE_RATE;
    const uint32_t chunk_ms    = CONFIG_VOICE_NODE_PCM_CHUNK_MS;
    const size_t   samples_per_chunk = (sample_rate * chunk_ms) / 1000;

    int16_t *buf = heap_caps_malloc(samples_per_chunk * sizeof(int16_t),
                                     MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (buf == NULL) {
        ESP_LOGE(TAG, "pcm buffer alloc failed");
        vTaskDelete(NULL);
    }

    ESP_LOGI(TAG, "stream: %lu ms chunks, %u samples, rate=%lu",
             (unsigned long)chunk_ms, (unsigned)samples_per_chunk, (unsigned long)sample_rate);

    int64_t last_rms_log = esp_timer_get_time() / 1000;
    uint32_t frames_sent = 0, frames_dropped = 0, frames_timeout = 0, frames_echo = 0, frames_sleep = 0, wake_hits = 0;

    while (true) {
        if (!s_wifi_ready) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        size_t got = 0;
        esp_err_t err = voice_mic_read(buf, samples_per_chunk, &got, 500);
        if (err != ESP_OK || got == 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        bool wake_detected = wake_detector_feed(buf, got);
        if (wake_detected) {
            wake_hits++;
#if CONFIG_VOICE_NODE_SPK_ENABLE
            play_control_beep();
#endif
            (void)voice_ws_send_text("{\"type\":\"wake\",\"state\":\"detected\",\"word\":\"nihaoxiaozhi\"}",
                                     CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
        }

        bool upload_allowed = true;
#if CONFIG_VOICE_NODE_WAKE_ENABLE
        if (wake_detector_ready()) {
            upload_allowed = wake_detector_is_awake();
        } else {
            upload_allowed = CONFIG_VOICE_NODE_WAKE_FAIL_OPEN;
        }
#endif

        if (should_suppress_mic()) {
            frames_echo++;
        } else if (upload_allowed && voice_ws_is_ready()) {
            size_t bytes = got * sizeof(int16_t);
            err = voice_ws_send_pcm(buf, bytes, CONFIG_VOICE_NODE_WS_SEND_TIMEOUT_MS);
            if (err == ESP_OK) frames_sent++;
            else if (err == ESP_ERR_TIMEOUT) frames_timeout++;
            else frames_dropped++;
        } else if (upload_allowed) {
            frames_dropped++;
        } else {
            frames_sleep++;
        }

        int64_t log_now = esp_timer_get_time() / 1000;
        if (log_now - last_rms_log >= 1000) {
            voice_mic_stats_t mic_stats = { 0 };
            voice_mic_get_last_stats(&mic_stats);
            ESP_LOGI(TAG, "mic raw_avg=%ld raw_peak=%ld pcm_avg=%ld pcm_peak=%ld clip=%lu sent=%lu sleep=%lu drop=%lu timeout=%lu echo=%lu wake=%lu ws=%d ready=%d",
                     (long)mic_stats.raw_avg_abs, (long)mic_stats.raw_peak_abs,
                     (long)mic_stats.pcm_avg_abs, (long)mic_stats.pcm_peak_abs,
                     (unsigned long)mic_stats.clipped_samples,
                     (unsigned long)frames_sent, (unsigned long)frames_sleep, (unsigned long)frames_dropped,
                     (unsigned long)frames_timeout, (unsigned long)frames_echo,
                     (unsigned long)wake_hits,
                     voice_ws_is_connected() ? 1 : 0, voice_ws_is_ready() ? 1 : 0);
            frames_sent = 0;
            frames_dropped = 0;
            frames_timeout = 0;
            frames_echo = 0;
            frames_sleep = 0;
            wake_hits = 0;
            last_rms_log = log_now;
        }
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    print_boot_banner();

#if CONFIG_OLED_DISPLAY_ENABLE
    esp_err_t oled_err = oled_display_init();
    if (oled_err == ESP_OK) {
        oled_display_boot_animation();
        oled_display_show_ready();
    } else {
        ESP_LOGW(TAG, "OLED disabled: %s", esp_err_to_name(oled_err));
    }
#endif

#if CONFIG_VOICE_NODE_MINIMAL_BOOT_DIAG
    ESP_LOGW(TAG, "minimal boot diagnostic mode: Wi-Fi, camera, mic, speaker, and WebSocket are disabled");
    while (true) {
        ESP_LOGI(TAG, "minimal diagnostic idle: free_heap=%lu", (unsigned long)esp_get_free_heap_size());
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
#endif

#if CONFIG_VISION_NODE_CAMERA_ONLY_DIAG
    ESP_LOGW(TAG, "camera-only diagnostic mode: Wi-Fi, MQTT, video stream, mic, speaker, and WebSocket are disabled");
    ESP_ERROR_CHECK(vision_node_start());
    return;
#endif

#if CONFIG_VOICE_NODE_SPK_ENABLE && CONFIG_VOICE_NODE_SPK_ONLY_TEST
    ESP_LOGW(TAG, "speaker-only debug mode: Wi-Fi, mic, WebSocket, and camera are disabled");
    ESP_ERROR_CHECK(init_speaker_once());
    while (true) {
        play_boot_test_tone();
        vTaskDelay(pdMS_TO_TICKS(1500));
    }
#endif

#if CONFIG_VOICE_NODE_SPK_ENABLE
    ESP_ERROR_CHECK(init_speaker_once());
#if CONFIG_VOICE_NODE_SPK_TEST_ON_BOOT
    play_boot_test_tone();
#endif
#endif

    wifi_start();

#if CONFIG_VISION_NODE_ENABLE && CONFIG_VISION_NODE_START_ON_BOOT
    ESP_ERROR_CHECK(vision_node_start());
    s_vision_started = true;
#elif CONFIG_VISION_NODE_ENABLE
    ESP_LOGW(TAG, "voice-first mode: camera monitor waits for voice command");
#endif

#if CONFIG_VISION_NODE_ENABLE_VOICE
    ESP_ERROR_CHECK(voice_mic_init(CONFIG_VOICE_NODE_SAMPLE_RATE));
#if CONFIG_VOICE_NODE_WAKE_ENABLE
    esp_err_t wake_err = wake_detector_init();
    if (wake_err != ESP_OK) {
        ESP_LOGW(TAG, "WakeNet disabled at runtime err=%s fail_open=%d",
                 esp_err_to_name(wake_err), CONFIG_VOICE_NODE_WAKE_FAIL_OPEN);
    }
#endif
#if CONFIG_VOICE_NODE_SPK_ENABLE
    ESP_ERROR_CHECK(init_speaker_once());
#else
    ESP_LOGW(TAG, "speaker playback disabled: microphone upload and voice control only");
#endif
    ESP_ERROR_CHECK(voice_ws_init(CONFIG_VOICE_NODE_GATEWAY_URI));
#if CONFIG_VOICE_NODE_SPK_ENABLE
    ESP_ERROR_CHECK(voice_ws_set_recv_callback(on_downstream_pcm));
#endif
    ESP_ERROR_CHECK(voice_ws_set_text_callback(on_ws_text));
    ESP_ERROR_CHECK(voice_ws_start());

    xTaskCreate(stream_task, "stream", 6144, NULL, 5, NULL);
#endif
}
