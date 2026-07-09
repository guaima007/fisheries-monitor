#include "vision_node.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_camera.h"
#include "esp_check.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/ledc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "img_converters.h"
#include "mqtt_client.h"
#include "video_stream.h"
#include "vision_model.h"

#ifndef CONFIG_VISION_NODE_ID
#define CONFIG_VISION_NODE_ID "vision-node-custom-pcb"
#endif
#ifndef CONFIG_VISION_NODE_FAST_MODE
#define CONFIG_VISION_NODE_FAST_MODE 0
#endif
#ifndef CONFIG_VISION_NODE_MODE_HIGH_RES_LLM
#define CONFIG_VISION_NODE_MODE_HIGH_RES_LLM 0
#endif
#ifndef CONFIG_VISION_NODE_MODE_LOCAL_RULE
#define CONFIG_VISION_NODE_MODE_LOCAL_RULE 0
#endif
#ifndef CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ
#define CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ 240
#endif
#ifndef CONFIG_VISION_NODE_MQTT_BROKER_URI
#define CONFIG_VISION_NODE_MQTT_BROKER_URI ""
#endif
#ifndef CONFIG_VISION_NODE_MQTT_USERNAME
#define CONFIG_VISION_NODE_MQTT_USERNAME ""
#endif
#ifndef CONFIG_VISION_NODE_MQTT_PASSWORD
#define CONFIG_VISION_NODE_MQTT_PASSWORD ""
#endif
#ifndef CONFIG_VISION_NODE_MQTT_TOPIC_PREFIX
#define CONFIG_VISION_NODE_MQTT_TOPIC_PREFIX "fisheries/fishery-001"
#endif
#ifndef CONFIG_VISION_NODE_MQTT_PERIOD_MS
#define CONFIG_VISION_NODE_MQTT_PERIOD_MS 5000
#endif
#ifndef CONFIG_VISION_NODE_CAPTURE_PERIOD_MS
#define CONFIG_VISION_NODE_CAPTURE_PERIOD_MS 100
#endif
#ifndef CONFIG_VIDEO_STREAM_ENABLE
#define CONFIG_VIDEO_STREAM_ENABLE 0
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_ONLY_DIAG
#define CONFIG_VISION_NODE_CAMERA_ONLY_DIAG 0
#endif
#ifndef CONFIG_VIDEO_STREAM_SENSOR_JPEG
#define CONFIG_VIDEO_STREAM_SENSOR_JPEG 0
#endif
#ifndef CONFIG_VIDEO_STREAM_URI
#define CONFIG_VIDEO_STREAM_URI ""
#endif
#ifndef CONFIG_VIDEO_STREAM_PERIOD_MS
#define CONFIG_VIDEO_STREAM_PERIOD_MS 100
#endif
#ifndef CONFIG_VIDEO_STREAM_EVERY_N
#define CONFIG_VIDEO_STREAM_EVERY_N 2
#endif
#ifndef CONFIG_VIDEO_JPEG_QUALITY_FAST
#define CONFIG_VIDEO_JPEG_QUALITY_FAST 16
#endif
#ifndef CONFIG_VIDEO_RGB565_BIG_ENDIAN
#define CONFIG_VIDEO_RGB565_BIG_ENDIAN 0
#endif
#ifndef CONFIG_VIDEO_STREAM_SEND_TIMEOUT_MS
#define CONFIG_VIDEO_STREAM_SEND_TIMEOUT_MS 300
#endif
#ifndef CONFIG_VISION_AI_EVERY_N
#define CONFIG_VISION_AI_EVERY_N 1
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_JPEG_QUALITY
#define CONFIG_VISION_NODE_CAMERA_JPEG_QUALITY (CONFIG_VISION_NODE_MODE_HIGH_RES_LLM ? 15 : 20)
#endif
#ifndef CONFIG_VISION_NODE_FRAME_SIZE_VGA
#define CONFIG_VISION_NODE_FRAME_SIZE_VGA 0
#endif
#ifndef CONFIG_VISION_NODE_FRAME_SIZE_SVGA
#define CONFIG_VISION_NODE_FRAME_SIZE_SVGA 0
#endif
#ifndef CONFIG_VISION_NODE_FRAME_SIZE_QVGA
#define CONFIG_VISION_NODE_FRAME_SIZE_QVGA CONFIG_VISION_NODE_MODE_HIGH_RES_LLM
#endif
#ifndef CONFIG_VISION_NODE_FRAME_SIZE_QQVGA
#define CONFIG_VISION_NODE_FRAME_SIZE_QQVGA (!CONFIG_VISION_NODE_MODE_HIGH_RES_LLM)
#endif
#ifndef CONFIG_VISION_NODE_RISK_WATCH_SCORE
#define CONFIG_VISION_NODE_RISK_WATCH_SCORE 40
#endif
#ifndef CONFIG_VISION_NODE_RISK_ALARM_SCORE
#define CONFIG_VISION_NODE_RISK_ALARM_SCORE 70
#endif
#ifndef CONFIG_VISION_NODE_ROI_X0_PCT
#define CONFIG_VISION_NODE_ROI_X0_PCT 8
#endif
#ifndef CONFIG_VISION_NODE_ROI_X1_PCT
#define CONFIG_VISION_NODE_ROI_X1_PCT 92
#endif
#ifndef CONFIG_VISION_NODE_ROI_Y0_PCT
#define CONFIG_VISION_NODE_ROI_Y0_PCT 35
#endif
#ifndef CONFIG_VISION_NODE_ROI_Y1_PCT
#define CONFIG_VISION_NODE_ROI_Y1_PCT 90
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_XCLK_GPIO
#define CONFIG_VISION_NODE_CAMERA_XCLK_GPIO 21
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_SIOD_GPIO
#define CONFIG_VISION_NODE_CAMERA_SIOD_GPIO 2
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_SIOC_GPIO
#define CONFIG_VISION_NODE_CAMERA_SIOC_GPIO 1
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_D0_GPIO
#define CONFIG_VISION_NODE_CAMERA_D0_GPIO 42
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_D1_GPIO
#define CONFIG_VISION_NODE_CAMERA_D1_GPIO 45
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_D2_GPIO
#define CONFIG_VISION_NODE_CAMERA_D2_GPIO 46
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_D3_GPIO
#define CONFIG_VISION_NODE_CAMERA_D3_GPIO 41
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_D4_GPIO
#define CONFIG_VISION_NODE_CAMERA_D4_GPIO 16
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_D5_GPIO
#define CONFIG_VISION_NODE_CAMERA_D5_GPIO 18
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_D6_GPIO
#define CONFIG_VISION_NODE_CAMERA_D6_GPIO 17
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_D7_GPIO
#define CONFIG_VISION_NODE_CAMERA_D7_GPIO 40
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_PCLK_GPIO
#define CONFIG_VISION_NODE_CAMERA_PCLK_GPIO 15
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_VSYNC_GPIO
#define CONFIG_VISION_NODE_CAMERA_VSYNC_GPIO 38
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_HREF_GPIO
#define CONFIG_VISION_NODE_CAMERA_HREF_GPIO 39
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_PWDN_GPIO
#define CONFIG_VISION_NODE_CAMERA_PWDN_GPIO 47
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_RESET_GPIO
#define CONFIG_VISION_NODE_CAMERA_RESET_GPIO -1
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_XCLK_HZ
#define CONFIG_VISION_NODE_CAMERA_XCLK_HZ (CONFIG_VISION_NODE_MODE_HIGH_RES_LLM ? 6000000 : 20000000)
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_PCLK_DIV
#define CONFIG_VISION_NODE_CAMERA_PCLK_DIV (CONFIG_VISION_NODE_MODE_HIGH_RES_LLM ? 31 : 8)
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_PCLK_INVERT
#define CONFIG_VISION_NODE_CAMERA_PCLK_INVERT 0
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_BRIGHTNESS
#define CONFIG_VISION_NODE_CAMERA_BRIGHTNESS 0
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_CONTRAST
#define CONFIG_VISION_NODE_CAMERA_CONTRAST 1
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_SATURATION
#define CONFIG_VISION_NODE_CAMERA_SATURATION 0
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_AWB
#define CONFIG_VISION_NODE_CAMERA_AWB 1
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_AEC
#define CONFIG_VISION_NODE_CAMERA_AEC 1
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_VFLIP
#define CONFIG_VISION_NODE_CAMERA_VFLIP 0
#endif
#ifndef CONFIG_VISION_NODE_CAMERA_HMIRROR
#define CONFIG_VISION_NODE_CAMERA_HMIRROR 0
#endif

#define VISION_NODE_USE_SENSOR_JPEG (CONFIG_VIDEO_STREAM_ENABLE && CONFIG_VIDEO_STREAM_SENSOR_JPEG)
#define VISION_NODE_USE_RGB565_CAPTURE (!VISION_NODE_USE_SENSOR_JPEG)

static const char *TAG = "vision_node";

#define VISION_PREVIEW_W 32
#define VISION_PREVIEW_H 24

typedef enum {
    VISION_RISK_NORMAL = 0,
    VISION_RISK_WATCH,
    VISION_RISK_ALARM,
} vision_risk_level_t;

typedef enum {
    VISION_CLASS_NORMAL = 0,
    VISION_CLASS_TURBID,
    VISION_CLASS_RESIDUAL_FEED,
    VISION_CLASS_FLOATING_FISH,
    VISION_CLASS_GLARE,
} vision_class_t;

typedef struct {
    bool camera_ok;
    uint32_t frame_id;
    int64_t ts_ms;
    uint16_t frame_w;
    uint16_t frame_h;
    uint8_t roi_x0_pct;
    uint8_t roi_x1_pct;
    uint8_t roi_y0_pct;
    uint8_t roi_y1_pct;
    uint8_t risk_score;
    vision_risk_level_t risk_level;
    char class_name[32];
    uint8_t confidence;
    uint8_t turbidity_score;
    uint8_t motion_score;
    uint8_t floating_score;
    uint8_t glare_score;
    uint8_t object_area_pct;
    uint8_t brightness;
    bool edge_fallback;
    bool fish_present;
    uint8_t fish_count;
    uint8_t fish_confidence;
    int fish_x;
    int fish_y;
    int fish_w;
    int fish_h;
    uint16_t fps_capture_x10;
    uint16_t fps_stream_x10;
    uint16_t fps_ai_x10;
    char reason[96];
} vision_result_t;

static QueueHandle_t s_frame_queue;
static SemaphoreHandle_t s_result_lock;
static esp_mqtt_client_handle_t s_mqtt;
static TaskHandle_t s_camera_task;
static TaskHandle_t s_vision_task;
static TaskHandle_t s_mqtt_task;
static volatile bool s_mqtt_connected;
static volatile bool s_vision_running;
static vision_result_t s_latest_result;
static uint32_t s_frame_id;
static uint32_t s_capture_frame_id;
static volatile uint16_t s_fps_capture_x10;
static volatile uint16_t s_fps_stream_x10;
static volatile uint16_t s_fps_ai_x10;
static char s_topic_state[128];
static char s_topic_event[128];
static char s_topic_history[128];

static const char *risk_level_str(vision_risk_level_t level)
{
    switch (level) {
    case VISION_RISK_WATCH:
        return "watch";
    case VISION_RISK_ALARM:
        return "alarm";
    case VISION_RISK_NORMAL:
    default:
        return "normal";
    }
}

static void make_topic(char *out, size_t out_len, const char *suffix)
{
    snprintf(out, out_len, "%s/%s", CONFIG_VISION_NODE_MQTT_TOPIC_PREFIX, suffix);
}

#if VISION_NODE_USE_RGB565_CAPTURE
static uint8_t s_prev_luma[VISION_PREVIEW_W * VISION_PREVIEW_H];
static bool s_prev_luma_valid;

static int clamp_int(int value, int min_value, int max_value)
{
    if (value < min_value) return min_value;
    if (value > max_value) return max_value;
    return value;
}

static const char *vision_class_str(vision_class_t cls)
{
    switch (cls) {
    case VISION_CLASS_TURBID:
        return "turbid";
    case VISION_CLASS_RESIDUAL_FEED:
        return "residual_feed";
    case VISION_CLASS_FLOATING_FISH:
        return "floating_fish";
    case VISION_CLASS_GLARE:
        return "glare";
    case VISION_CLASS_NORMAL:
    default:
        return "normal";
    }
}

static uint8_t rgb565_luma(uint16_t px, uint8_t *r8, uint8_t *g8, uint8_t *b8)
{
    uint8_t r = (uint8_t)(((px >> 11) & 0x1f) << 3);
    uint8_t g = (uint8_t)(((px >> 5) & 0x3f) << 2);
    uint8_t b = (uint8_t)((px & 0x1f) << 3);
    if (r8) *r8 = r;
    if (g8) *g8 = g;
    if (b8) *b8 = b;
    return (uint8_t)(((uint16_t)r * 30 + (uint16_t)g * 59 + (uint16_t)b * 11) / 100);
}

static uint16_t rgb565_pixel_at(const uint8_t *buf, size_t index)
{
    const uint8_t lo = buf[index * 2];
    const uint8_t hi = buf[index * 2 + 1];
#if CONFIG_VIDEO_RGB565_BIG_ENDIAN
    return ((uint16_t)lo << 8) | hi;
#else
    return ((uint16_t)hi << 8) | lo;
#endif
}

static uint8_t clamp_u8(int value)
{
    if (value < 0) return 0;
    if (value > 255) return 255;
    return (uint8_t)value;
}

static uint8_t yuv422_luma(const uint8_t *buf, int width, int x, int y, uint8_t *r8, uint8_t *g8, uint8_t *b8)
{
    const size_t pair_index = ((size_t)y * width + (x & ~1)) * 2;
    const uint8_t y0 = buf[pair_index + 0];
    const uint8_t u = buf[pair_index + 1];
    const uint8_t y1 = buf[pair_index + 2];
    const uint8_t v = buf[pair_index + 3];
    const uint8_t yy = (x & 1) ? y1 : y0;
    const int c = (int)yy - 16;
    const int d = (int)u - 128;
    const int e = (int)v - 128;
    const uint8_t r = clamp_u8((298 * c + 409 * e + 128) >> 8);
    const uint8_t g = clamp_u8((298 * c - 100 * d - 208 * e + 128) >> 8);
    const uint8_t b = clamp_u8((298 * c + 516 * d + 128) >> 8);
    if (r8) *r8 = r;
    if (g8) *g8 = g;
    if (b8) *b8 = b;
    return yy;
}

static void analyze_rgb565_frame(const camera_fb_t *fb, vision_result_t *out)
{
    static vision_risk_level_t level_hist[5] = { VISION_RISK_NORMAL };
    static vision_class_t class_hist[5] = { VISION_CLASS_NORMAL };
    static int hist_pos;
    static int hist_count;
    static int ema_risk = -1;

    memset(out, 0, sizeof(*out));
    out->camera_ok = true;
    out->frame_id = ++s_frame_id;
    out->ts_ms = esp_timer_get_time() / 1000;
    out->frame_w = fb->width;
    out->frame_h = fb->height;
    out->roi_x0_pct = (uint8_t)clamp_int(CONFIG_VISION_NODE_ROI_X0_PCT, 0, 95);
    out->roi_x1_pct = (uint8_t)clamp_int(CONFIG_VISION_NODE_ROI_X1_PCT, out->roi_x0_pct + 5, 100);
    out->roi_y0_pct = (uint8_t)clamp_int(CONFIG_VISION_NODE_ROI_Y0_PCT, 0, 95);
    out->roi_y1_pct = (uint8_t)clamp_int(CONFIG_VISION_NODE_ROI_Y1_PCT, out->roi_y0_pct + 5, 100);
    out->fps_capture_x10 = s_fps_capture_x10;
    out->fps_stream_x10 = s_fps_stream_x10;
    out->fps_ai_x10 = s_fps_ai_x10;

    const int width = fb->width;
    const int height = fb->height;
    const int roi_x0 = width * out->roi_x0_pct / 100;
    const int roi_x1 = width * out->roi_x1_pct / 100;
    const int roi_y0 = height * out->roi_y0_pct / 100;
    const int roi_y1 = height * out->roi_y1_pct / 100;
    int64_t sum_luma = 0;
    int64_t sum_r = 0;
    int64_t sum_g = 0;
    int64_t sum_b = 0;
    int64_t sum_color_delta = 0;
    uint32_t object_count = 0;
    uint32_t glare_count = 0;
    uint32_t brown_count = 0;
    uint32_t sample_count = 0;
    uint8_t grid[VISION_PREVIEW_W * VISION_PREVIEW_H] = {0};

    for (int gy = 0; gy < VISION_PREVIEW_H; gy++) {
        int y = roi_y0 + ((roi_y1 - roi_y0) * gy) / VISION_PREVIEW_H;
        for (int gx = 0; gx < VISION_PREVIEW_W; gx++) {
            int x = roi_x0 + ((roi_x1 - roi_x0) * gx) / VISION_PREVIEW_W;
            uint8_t r = 0, g = 0, b = 0;
            uint8_t luma;
            if (fb->format == PIXFORMAT_YUV422) {
                luma = yuv422_luma(fb->buf, width, x, y, &r, &g, &b);
            } else {
                luma = rgb565_luma(rgb565_pixel_at(fb->buf, y * width + x), &r, &g, &b);
            }
            grid[gy * VISION_PREVIEW_W + gx] = luma;
            sum_luma += luma;
            sum_r += r;
            sum_g += g;
            sum_b += b;
            int color_delta = abs((int)r - (int)g) + abs((int)g - (int)b) + abs((int)r - (int)b);
            sum_color_delta += color_delta;
            bool glare_pixel = luma > 210 && color_delta < 70;
            bool object_pixel = !glare_pixel && luma > 35 && luma < 215 && color_delta > 80;
            if (glare_pixel) glare_count++;
            if (object_pixel) object_count++;
            if (!glare_pixel && r > g && g > b && r > 80 && color_delta > 40) {
                brown_count++;
            }
            sample_count++;
        }
    }

    int avg_luma = sample_count ? (int)(sum_luma / sample_count) : 0;
    int avg_r = sample_count ? (int)(sum_r / sample_count) : 0;
    int avg_g = sample_count ? (int)(sum_g / sample_count) : 0;
    int avg_b = sample_count ? (int)(sum_b / sample_count) : 0;
    int avg_color_delta = sample_count ? (int)(sum_color_delta / sample_count) : 0;
    int object_pct = sample_count ? (int)(object_count * 100 / sample_count) : 0;
    int glare_pct = sample_count ? (int)(glare_count * 100 / sample_count) : 0;
    int brown_pct = sample_count ? (int)(brown_count * 100 / sample_count) : 0;

    int motion_avg = 0;
    if (s_prev_luma_valid) {
        int motion_sum = 0;
        for (int i = 0; i < VISION_PREVIEW_W * VISION_PREVIEW_H; i++) {
            motion_sum += abs((int)grid[i] - (int)s_prev_luma[i]);
        }
        motion_avg = motion_sum / (VISION_PREVIEW_W * VISION_PREVIEW_H);
    }
    memcpy(s_prev_luma, grid, sizeof(s_prev_luma));
    s_prev_luma_valid = true;

    int low_brightness = clamp_int((120 - avg_luma) * 100 / 120, 0, 100);
    int low_color_detail = clamp_int((65 - avg_color_delta) * 100 / 65, 0, 100);
    int brown_score = clamp_int(brown_pct * 6, 0, 100);
    int turbidity = clamp_int((low_brightness * 35 + low_color_detail * 35 + brown_score * 30) / 100, 0, 100);
    int glare = clamp_int(glare_pct * 7, 0, 100);
    int floating = clamp_int(object_pct * 8, 0, 100);
    int motion = clamp_int(motion_avg * 3, 0, 100);
    if (glare >= 55 && object_pct < 12) {
        floating = floating * 35 / 100;
    }

    out->brightness = (uint8_t)clamp_int(avg_luma, 0, 255);
    out->turbidity_score = (uint8_t)turbidity;
    out->floating_score = (uint8_t)floating;
    out->motion_score = (uint8_t)motion;
    out->glare_score = (uint8_t)glare;
    out->object_area_pct = (uint8_t)clamp_int(object_pct, 0, 100);

    vision_class_t raw_class = VISION_CLASS_NORMAL;
    int raw_confidence = clamp_int(100 - (turbidity > floating ? turbidity : floating), 0, 100);
    int raw_risk = turbidity > floating ? turbidity : floating;
    if (glare >= 55 && floating < 45) {
        raw_class = VISION_CLASS_GLARE;
        raw_confidence = glare;
        raw_risk = glare > 70 ? 35 : 25;
    } else if (floating >= 65 && motion < 35) {
        raw_class = VISION_CLASS_FLOATING_FISH;
        raw_confidence = clamp_int(floating + (35 - motion), 0, 100);
    } else if (floating >= 45) {
        raw_class = VISION_CLASS_RESIDUAL_FEED;
        raw_confidence = floating;
    } else if (turbidity >= 50) {
        raw_class = VISION_CLASS_TURBID;
        raw_confidence = turbidity;
    }
    raw_risk = clamp_int(raw_risk, 0, 100);
    ema_risk = ema_risk < 0 ? raw_risk : (ema_risk * 3 + raw_risk * 2) / 5;

    vision_risk_level_t raw_level = VISION_RISK_NORMAL;
    if (ema_risk >= CONFIG_VISION_NODE_RISK_ALARM_SCORE) {
        raw_level = VISION_RISK_ALARM;
    } else if (ema_risk >= CONFIG_VISION_NODE_RISK_WATCH_SCORE) {
        raw_level = VISION_RISK_WATCH;
    }
    level_hist[hist_pos] = raw_level;
    class_hist[hist_pos] = raw_class;
    hist_pos = (hist_pos + 1) % 5;
    if (hist_count < 5) hist_count++;

    int watch_or_alarm_count = 0;
    int alarm_count = 0;
    int class_count[5] = {0};
    for (int i = 0; i < hist_count; i++) {
        if (level_hist[i] >= VISION_RISK_WATCH) watch_or_alarm_count++;
        if (level_hist[i] == VISION_RISK_ALARM) alarm_count++;
        class_count[class_hist[i]]++;
    }

    out->risk_score = (uint8_t)clamp_int(ema_risk, 0, 100);
    if (alarm_count >= 3) {
        out->risk_level = VISION_RISK_ALARM;
    } else if (watch_or_alarm_count >= 3) {
        out->risk_level = VISION_RISK_WATCH;
    } else {
        out->risk_level = VISION_RISK_NORMAL;
    }
    vision_class_t stable_class = raw_class;
    int best_count = 0;
    for (int i = 0; i < 5; i++) {
        if (class_count[i] > best_count) {
            best_count = class_count[i];
            stable_class = (vision_class_t)i;
        }
    }
    if (out->risk_level == VISION_RISK_NORMAL && stable_class != VISION_CLASS_GLARE) {
        stable_class = VISION_CLASS_NORMAL;
    }
    strlcpy(out->class_name, vision_class_str(stable_class), sizeof(out->class_name));
    out->confidence = (uint8_t)clamp_int(raw_confidence, 0, 100);
    if (stable_class == VISION_CLASS_GLARE) {
        snprintf(out->reason, sizeof(out->reason), "Local vision glare: reflection ignored for water-risk control");
    } else if (stable_class == VISION_CLASS_FLOATING_FISH) {
        snprintf(out->reason, sizeof(out->reason), "Local vision alarm: stable floating object on water surface");
    } else if (stable_class == VISION_CLASS_RESIDUAL_FEED) {
        snprintf(out->reason, sizeof(out->reason), "Local vision warning: floating residue or object detected");
    } else if (stable_class == VISION_CLASS_TURBID) {
        snprintf(out->reason, sizeof(out->reason), "Local vision warning: water appears turbid");
    } else {
        snprintf(out->reason, sizeof(out->reason), "Local vision normal: water surface looks stable");
    }

    ESP_LOGI(TAG,
             "frame=%lu class=%s risk=%u level=%s bright=%u turb=%u float=%u glare=%u obj=%u motion=%u fps=%u.%u/%u.%u/%u.%u rgb=%d/%d/%d",
             (unsigned long)out->frame_id, out->class_name, out->risk_score,
             risk_level_str(out->risk_level), out->brightness, out->turbidity_score,
             out->floating_score, out->glare_score, out->object_area_pct, out->motion_score,
             out->fps_capture_x10 / 10, out->fps_capture_x10 % 10,
             out->fps_stream_x10 / 10, out->fps_stream_x10 % 10,
             out->fps_ai_x10 / 10, out->fps_ai_x10 % 10,
             avg_r, avg_g, avg_b);
}
#endif

#if VISION_NODE_USE_RGB565_CAPTURE
static void apply_fish_model_result(const vision_model_result_t *model, vision_result_t *out)
{
    if (model == NULL || out == NULL) {
        return;
    }
    out->edge_fallback = true;
    out->fish_present = model->fish_count > 0;
    out->fish_count = out->fish_present ? 1 : 0;
    out->fish_confidence = 0;
    if (model->fish_count > 0) {
        const vision_model_detection_t *det = &model->detections[0];
        out->fish_confidence = (uint8_t)clamp_int((int)(det->confidence * 100.0f), 0, 100);
        out->fish_x = det->x;
        out->fish_y = det->y;
        out->fish_w = det->w;
        out->fish_h = det->h;
    }
    snprintf(out->reason, sizeof(out->reason), "%s", model->reason);
    if (out->fish_present) {
        out->risk_level = VISION_RISK_NORMAL;
        out->risk_score = 0;
        strlcpy(out->class_name, "fish_present", sizeof(out->class_name));
        out->confidence = out->fish_confidence;
    } else {
        out->risk_level = VISION_RISK_ALARM;
        out->risk_score = 80;
        strlcpy(out->class_name, "no_fish_detected", sizeof(out->class_name));
        out->confidence = 80;
    }
}
#endif

static void make_video_result(const camera_fb_t *fb, vision_result_t *out)
{
    memset(out, 0, sizeof(*out));
    out->camera_ok = true;
    out->frame_id = ++s_frame_id;
    out->ts_ms = esp_timer_get_time() / 1000;
    out->frame_w = fb->width;
    out->frame_h = fb->height;
    out->fps_capture_x10 = s_fps_capture_x10;
    out->fps_stream_x10 = s_fps_stream_x10;
    out->fps_ai_x10 = s_fps_ai_x10;
    out->risk_level = VISION_RISK_NORMAL;
    out->risk_score = 0;
    out->confidence = 100;
#if VISION_NODE_USE_SENSOR_JPEG
    strlcpy(out->class_name, "high_res_llm_capture", sizeof(out->class_name));
    snprintf(out->reason, sizeof(out->reason), "High-res JPEG captured locally; cloud multimodal LLM handles diagnosis");
#else
    strlcpy(out->class_name, "video_stream", sizeof(out->class_name));
    snprintf(out->reason, sizeof(out->reason), "Video stream frame captured locally");
#endif
}

static framesize_t camera_frame_size(void)
{
#if CONFIG_VISION_NODE_FRAME_SIZE_SVGA
    return FRAMESIZE_SVGA;
#elif CONFIG_VISION_NODE_FRAME_SIZE_VGA
    return FRAMESIZE_VGA;
#elif CONFIG_VISION_NODE_FRAME_SIZE_QVGA
    return FRAMESIZE_QVGA;
#else
    return FRAMESIZE_QQVGA;
#endif
}

static const char *camera_frame_name(framesize_t frame_size)
{
    switch (frame_size) {
    case FRAMESIZE_SVGA: return "SVGA";
    case FRAMESIZE_VGA: return "VGA";
    case FRAMESIZE_QVGA: return "QVGA";
    case FRAMESIZE_QQVGA: return "QQVGA";
    default: return "custom";
    }
}

static pixformat_t camera_pixel_format(void)
{
#if VISION_NODE_USE_SENSOR_JPEG
    return PIXFORMAT_JPEG;
#else
    return PIXFORMAT_RGB565;
#endif
}

static const char *camera_format_name(pixformat_t fmt)
{
    switch (fmt) {
    case PIXFORMAT_JPEG: return "JPEG";
    case PIXFORMAT_RGB565: return "RGB565";
    case PIXFORMAT_YUV422: return "YUV422";
    default: return "unknown";
    }
}

static esp_err_t camera_start(void)
{
    const framesize_t frame_size = camera_frame_size();
    const pixformat_t pixel_format = camera_pixel_format();
    camera_config_t cfg = {
        .pin_pwdn = CONFIG_VISION_NODE_CAMERA_PWDN_GPIO,
        .pin_reset = CONFIG_VISION_NODE_CAMERA_RESET_GPIO,
        .pin_xclk = CONFIG_VISION_NODE_CAMERA_XCLK_GPIO,
        .pin_sccb_sda = CONFIG_VISION_NODE_CAMERA_SIOD_GPIO,
        .pin_sccb_scl = CONFIG_VISION_NODE_CAMERA_SIOC_GPIO,
        .pin_d7 = CONFIG_VISION_NODE_CAMERA_D7_GPIO,
        .pin_d6 = CONFIG_VISION_NODE_CAMERA_D6_GPIO,
        .pin_d5 = CONFIG_VISION_NODE_CAMERA_D5_GPIO,
        .pin_d4 = CONFIG_VISION_NODE_CAMERA_D4_GPIO,
        .pin_d3 = CONFIG_VISION_NODE_CAMERA_D3_GPIO,
        .pin_d2 = CONFIG_VISION_NODE_CAMERA_D2_GPIO,
        .pin_d1 = CONFIG_VISION_NODE_CAMERA_D1_GPIO,
        .pin_d0 = CONFIG_VISION_NODE_CAMERA_D0_GPIO,
        .pin_vsync = CONFIG_VISION_NODE_CAMERA_VSYNC_GPIO,
        .pin_href = CONFIG_VISION_NODE_CAMERA_HREF_GPIO,
        .pin_pclk = CONFIG_VISION_NODE_CAMERA_PCLK_GPIO,
        .xclk_freq_hz = CONFIG_VISION_NODE_CAMERA_XCLK_HZ,
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = pixel_format,
        .frame_size = frame_size,
        .jpeg_quality = CONFIG_VISION_NODE_CAMERA_JPEG_QUALITY,
        .fb_count = VISION_NODE_USE_SENSOR_JPEG ? 2 : 1,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = VISION_NODE_USE_SENSOR_JPEG ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY,
    };

    ESP_RETURN_ON_ERROR(esp_camera_init(&cfg), TAG, "esp_camera_init failed");
    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor != NULL) {
        camera_sensor_info_t *info = esp_camera_sensor_get_info(&sensor->id);
        ESP_LOGI(TAG,
                 "camera sensor=%s pid=0x%04x ver=0x%02x mid=0x%02x%02x support_jpeg=%d",
                 info ? info->name : "unknown",
                 sensor->id.PID,
                 sensor->id.VER,
                 sensor->id.MIDH,
                 sensor->id.MIDL,
                 info ? (int)info->support_jpeg : -1);
        if (sensor->set_brightness) {
            sensor->set_brightness(sensor, CONFIG_VISION_NODE_CAMERA_BRIGHTNESS);
        }
        if (sensor->set_contrast) {
            sensor->set_contrast(sensor, CONFIG_VISION_NODE_CAMERA_CONTRAST);
        }
        if (sensor->set_saturation) {
            sensor->set_saturation(sensor, CONFIG_VISION_NODE_CAMERA_SATURATION);
        }
        if (sensor->set_whitebal) {
            sensor->set_whitebal(sensor, CONFIG_VISION_NODE_CAMERA_AWB ? 1 : 0);
        }
        if (sensor->set_exposure_ctrl) {
            sensor->set_exposure_ctrl(sensor, CONFIG_VISION_NODE_CAMERA_AEC ? 1 : 0);
        }
        if (sensor->set_vflip) {
            sensor->set_vflip(sensor, CONFIG_VISION_NODE_CAMERA_VFLIP ? 1 : 0);
        }
        if (sensor->set_hmirror) {
            sensor->set_hmirror(sensor, CONFIG_VISION_NODE_CAMERA_HMIRROR ? 1 : 0);
        }
        if (sensor->id.PID == OV2640_PID && sensor->set_reg) {
            /* esp32-camera encodes OV2640 bank in bit 8 for sensor->set_reg(). */
            sensor->set_reg(sensor, 0x00d3, 0xff, CONFIG_VISION_NODE_CAMERA_PCLK_DIV);
            sensor->set_reg(sensor, 0x0115, 0x10, CONFIG_VISION_NODE_CAMERA_PCLK_INVERT ? 0x10 : 0x00);
            ESP_LOGI(TAG,
                     "OV2640 timing applied: pclk_div=%d pclk_edge=%d",
                     CONFIG_VISION_NODE_CAMERA_PCLK_DIV,
                     CONFIG_VISION_NODE_CAMERA_PCLK_INVERT ? 1 : 0);
        }
    }
    const char *frame_name = camera_frame_name(frame_size);
    const char *format_name = camera_format_name(pixel_format);
    ESP_LOGI(TAG,
             "camera ready: cpu_mhz=%d frame=%s format=%s xclk_hz=%d pclk_div=%d pclk_edge=%d rgb565_be=%d fb_count=%d quality=%d fast_quality=%d stream_every=%d ai_every=%d roi=%d/%d/%d/%d pins d0-d7=%d/%d/%d/%d/%d/%d/%d/%d xclk=%d pclk=%d vsync=%d href=%d siod=%d sioc=%d pwdn=%d reset=%d",
             CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
             frame_name,
             format_name,
             (int)cfg.xclk_freq_hz,
             CONFIG_VISION_NODE_CAMERA_PCLK_DIV,
             CONFIG_VISION_NODE_CAMERA_PCLK_INVERT ? 1 : 0,
             CONFIG_VIDEO_RGB565_BIG_ENDIAN ? 1 : 0,
             (int)cfg.fb_count,
             (int)cfg.jpeg_quality,
             CONFIG_VIDEO_JPEG_QUALITY_FAST,
             CONFIG_VIDEO_STREAM_EVERY_N,
             CONFIG_VISION_AI_EVERY_N,
             CONFIG_VISION_NODE_ROI_X0_PCT,
             CONFIG_VISION_NODE_ROI_X1_PCT,
             CONFIG_VISION_NODE_ROI_Y0_PCT,
             CONFIG_VISION_NODE_ROI_Y1_PCT,
             CONFIG_VISION_NODE_CAMERA_D0_GPIO,
             CONFIG_VISION_NODE_CAMERA_D1_GPIO,
             CONFIG_VISION_NODE_CAMERA_D2_GPIO,
             CONFIG_VISION_NODE_CAMERA_D3_GPIO,
             CONFIG_VISION_NODE_CAMERA_D4_GPIO,
             CONFIG_VISION_NODE_CAMERA_D5_GPIO,
             CONFIG_VISION_NODE_CAMERA_D6_GPIO,
             CONFIG_VISION_NODE_CAMERA_D7_GPIO,
             CONFIG_VISION_NODE_CAMERA_XCLK_GPIO,
             CONFIG_VISION_NODE_CAMERA_PCLK_GPIO,
             CONFIG_VISION_NODE_CAMERA_VSYNC_GPIO,
             CONFIG_VISION_NODE_CAMERA_HREF_GPIO,
             CONFIG_VISION_NODE_CAMERA_SIOD_GPIO,
             CONFIG_VISION_NODE_CAMERA_SIOC_GPIO,
             CONFIG_VISION_NODE_CAMERA_PWDN_GPIO,
             CONFIG_VISION_NODE_CAMERA_RESET_GPIO);
    return ESP_OK;
}

static void camera_task(void *arg)
{
    (void)arg;
    uint32_t capture_count = 0;
    uint32_t stream_count = 0;
    uint32_t capture_fail_count = 0;
    int64_t last_fps_ms = esp_timer_get_time() / 1000;

    while (s_vision_running) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (fb == NULL) {
            ESP_LOGW(TAG, "camera capture failed");
            capture_fail_count++;
            if (s_vision_running && capture_fail_count >= 5) {
                ESP_LOGW(TAG, "camera capture failed %lu times, restarting camera", (unsigned long)capture_fail_count);
                esp_camera_deinit();
                vTaskDelay(pdMS_TO_TICKS(300));
                if (s_vision_running) {
                    ESP_ERROR_CHECK_WITHOUT_ABORT(camera_start());
                }
                capture_fail_count = 0;
            }
            vTaskDelay(pdMS_TO_TICKS(CONFIG_VISION_NODE_CAPTURE_PERIOD_MS));
            continue;
        }
        capture_fail_count = 0;
        uint32_t capture_id = ++s_capture_frame_id;
        capture_count++;
        if (fb->format == PIXFORMAT_JPEG) {
            if (fb->len < 2 || fb->buf[0] != 0xff || fb->buf[1] != 0xd8) {
                ESP_LOGW(TAG, "invalid jpeg frame: len=%u head=%02x%02x, restarting camera",
                         (unsigned)fb->len,
                         fb->len > 0 ? fb->buf[0] : 0,
                         fb->len > 1 ? fb->buf[1] : 0);
                esp_camera_fb_return(fb);
                esp_camera_deinit();
                vTaskDelay(pdMS_TO_TICKS(300));
                if (s_vision_running) {
                    ESP_ERROR_CHECK_WITHOUT_ABORT(camera_start());
                }
                vTaskDelay(pdMS_TO_TICKS(CONFIG_VISION_NODE_CAPTURE_PERIOD_MS));
                continue;
            }
            vision_result_t result;
            make_video_result(fb, &result);
            if (CONFIG_VIDEO_STREAM_ENABLE && video_stream_is_ready()) {
                esp_err_t err = video_stream_send_jpeg(fb->buf,
                                                       fb->len,
                                                       result.frame_id,
                                                       CONFIG_VIDEO_STREAM_SEND_TIMEOUT_MS);
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "video send failed: %s len=%u", esp_err_to_name(err), (unsigned)fb->len);
                } else {
                    stream_count++;
                }
            }
            if (xSemaphoreTake(s_result_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
                s_latest_result = result;
                xSemaphoreGive(s_result_lock);
            }
            if ((result.frame_id % 25) == 0) {
                ESP_LOGI(TAG, "video frame=%lu bytes=%u ws=%d",
                         (unsigned long)result.frame_id,
                         (unsigned)fb->len,
                         video_stream_is_ready() ? 1 : 0);
            }
            esp_camera_fb_return(fb);
            int64_t now_ms = esp_timer_get_time() / 1000;
            int64_t elapsed_ms = now_ms - last_fps_ms;
            if (elapsed_ms >= 1000) {
                s_fps_capture_x10 = (uint16_t)((capture_count * 10000ULL) / elapsed_ms);
                s_fps_stream_x10 = (uint16_t)((stream_count * 10000ULL) / elapsed_ms);
                s_fps_ai_x10 = 0;
                ESP_LOGI(TAG, "fps capture=%u.%u stream=%u.%u llm=cloud",
                         s_fps_capture_x10 / 10, s_fps_capture_x10 % 10,
                         s_fps_stream_x10 / 10, s_fps_stream_x10 % 10);
                capture_count = 0;
                stream_count = 0;
                last_fps_ms = now_ms;
            }
            vTaskDelay(pdMS_TO_TICKS(CONFIG_VISION_NODE_CAPTURE_PERIOD_MS));
            continue;
        }
        if (fb->format != PIXFORMAT_RGB565 && fb->format != PIXFORMAT_YUV422) {
            ESP_LOGW(TAG, "unexpected pixel format=%d", fb->format);
            esp_camera_fb_return(fb);
            vTaskDelay(pdMS_TO_TICKS(CONFIG_VISION_NODE_CAPTURE_PERIOD_MS));
            continue;
        }
#if CONFIG_VIDEO_STREAM_ENABLE
        bool should_stream = (capture_id % CONFIG_VIDEO_STREAM_EVERY_N) == 0;
        if (should_stream && video_stream_is_ready()) {
            uint8_t *jpg_buf = NULL;
            size_t jpg_len = 0;
            if (fb->format == PIXFORMAT_RGB565) {
                jpgSetRgb565BE(CONFIG_VIDEO_RGB565_BIG_ENDIAN ? true : false);
            }
            bool ok = frame2jpg(fb, CONFIG_VIDEO_JPEG_QUALITY_FAST, &jpg_buf, &jpg_len);
            if (ok && jpg_buf != NULL && jpg_len > 0) {
                esp_err_t err = video_stream_send_jpeg(jpg_buf,
                                                       jpg_len,
                                                       capture_id,
                                                       CONFIG_VIDEO_STREAM_SEND_TIMEOUT_MS);
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "rgb565 video send failed: %s len=%u", esp_err_to_name(err), (unsigned)jpg_len);
                } else {
                    stream_count++;
                }
                if ((capture_id % 50) == 0) {
                    ESP_LOGI(TAG, "rgb565 video frame=%lu raw=%u jpg=%u ws=%d",
                             (unsigned long)capture_id,
                             (unsigned)fb->len,
                             (unsigned)jpg_len,
                             video_stream_is_ready() ? 1 : 0);
                }
            } else {
                ESP_LOGW(TAG, "rgb565 to jpeg failed raw=%u", (unsigned)fb->len);
            }
            free(jpg_buf);
        }
#endif
        bool should_ai = (capture_id % CONFIG_VISION_AI_EVERY_N) == 0;
        if (should_ai && xQueueSend(s_frame_queue, &fb, 0) == pdTRUE) {
            fb = NULL;
        }
        if (fb != NULL) {
            esp_camera_fb_return(fb);
        }
        int64_t now_ms = esp_timer_get_time() / 1000;
        int64_t elapsed_ms = now_ms - last_fps_ms;
        if (elapsed_ms >= 1000) {
            s_fps_capture_x10 = (uint16_t)((capture_count * 10000ULL) / elapsed_ms);
            s_fps_stream_x10 = (uint16_t)((stream_count * 10000ULL) / elapsed_ms);
            ESP_LOGI(TAG, "fps capture=%u.%u stream=%u.%u ai=%u.%u",
                     s_fps_capture_x10 / 10, s_fps_capture_x10 % 10,
                     s_fps_stream_x10 / 10, s_fps_stream_x10 % 10,
                     s_fps_ai_x10 / 10, s_fps_ai_x10 % 10);
            capture_count = 0;
            stream_count = 0;
            last_fps_ms = now_ms;
        }
        vTaskDelay(pdMS_TO_TICKS(CONFIG_VISION_NODE_CAPTURE_PERIOD_MS));
    }

    esp_camera_deinit();
    s_camera_task = NULL;
    ESP_LOGI(TAG, "camera task stopped");
    vTaskDelete(NULL);
}

#if VISION_NODE_USE_RGB565_CAPTURE
static void vision_task(void *arg)
{
    (void)arg;
    uint32_t ai_count = 0;
    int64_t last_fps_ms = esp_timer_get_time() / 1000;

    while (s_vision_running) {
        camera_fb_t *fb = NULL;
        if (xQueueReceive(s_frame_queue, &fb, pdMS_TO_TICKS(200)) != pdTRUE || fb == NULL) {
            continue;
        }
        vision_result_t result;
        analyze_rgb565_frame(fb, &result);
        if (vision_model_is_available() || vision_model_init() == ESP_OK) {
            vision_model_result_t model_result;
            esp_err_t model_err = vision_model_infer_rgb565(fb->buf,
                                                            fb->len,
                                                            fb->width,
                                                            fb->height,
                                                            result.frame_id,
                                                            &model_result);
            if (model_err == ESP_OK) {
                apply_fish_model_result(&model_result, &result);
            } else {
                ESP_LOGW(TAG, "fish model infer failed: %s", esp_err_to_name(model_err));
            }
        }
        ai_count++;
        esp_camera_fb_return(fb);

        if (xSemaphoreTake(s_result_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_latest_result = result;
            xSemaphoreGive(s_result_lock);
        }
        int64_t now_ms = esp_timer_get_time() / 1000;
        int64_t elapsed_ms = now_ms - last_fps_ms;
        if (elapsed_ms >= 1000) {
            s_fps_ai_x10 = (uint16_t)((ai_count * 10000ULL) / elapsed_ms);
            ai_count = 0;
            last_fps_ms = now_ms;
        }
    }
    s_vision_task = NULL;
    ESP_LOGI(TAG, "vision task stopped");
    vTaskDelete(NULL);
}
#endif

static cJSON *create_result_json(const vision_result_t *result)
{
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) return NULL;
    cJSON_AddStringToObject(root, "node_id", CONFIG_VISION_NODE_ID);
    if (result->edge_fallback) {
        cJSON_AddStringToObject(root, "type", "fish_detection");
        cJSON_AddBoolToObject(root, "edge_fallback", true);
        cJSON_AddStringToObject(root, "model_backend", "esp-dl");
        cJSON_AddBoolToObject(root, "fish_present", result->fish_present);
        cJSON_AddNumberToObject(root, "fish_count", result->fish_count);
        cJSON *classes = cJSON_AddArrayToObject(root, "classes_seen");
        if (classes != NULL && result->fish_present) {
            cJSON_AddItemToArray(classes, cJSON_CreateString("fish"));
        }
        cJSON *detections = cJSON_AddArrayToObject(root, "detections");
        if (detections != NULL && result->fish_present) {
            cJSON *det = cJSON_CreateObject();
            if (det != NULL) {
                cJSON_AddStringToObject(det, "class_name", "fish");
                cJSON_AddNumberToObject(det, "confidence", (double)result->fish_confidence / 100.0);
                cJSON *bbox = cJSON_AddArrayToObject(det, "bbox");
                if (bbox != NULL) {
                    cJSON_AddItemToArray(bbox, cJSON_CreateNumber(result->fish_x));
                    cJSON_AddItemToArray(bbox, cJSON_CreateNumber(result->fish_y));
                    cJSON_AddItemToArray(bbox, cJSON_CreateNumber(result->fish_w));
                    cJSON_AddItemToArray(bbox, cJSON_CreateNumber(result->fish_h));
                }
                cJSON_AddItemToArray(detections, det);
            }
        }
    }
    cJSON_AddBoolToObject(root, "camera_ok", result->camera_ok);
    cJSON_AddNumberToObject(root, "frame_id", result->frame_id);
    cJSON_AddNumberToObject(root, "ts_ms", result->ts_ms);
    cJSON_AddNumberToObject(root, "frame_w", result->frame_w);
    cJSON_AddNumberToObject(root, "frame_h", result->frame_h);
    cJSON_AddNumberToObject(root, "roi_x0_pct", result->roi_x0_pct);
    cJSON_AddNumberToObject(root, "roi_x1_pct", result->roi_x1_pct);
    cJSON_AddNumberToObject(root, "roi_y0_pct", result->roi_y0_pct);
    cJSON_AddNumberToObject(root, "roi_y1_pct", result->roi_y1_pct);
    cJSON_AddStringToObject(root, "risk_level", risk_level_str(result->risk_level));
    cJSON_AddNumberToObject(root, "risk_score", result->risk_score);
    cJSON_AddStringToObject(root, "class_name", result->class_name);
    cJSON_AddNumberToObject(root, "confidence", result->confidence);
    cJSON_AddStringToObject(root, "model_class", result->class_name);
    cJSON_AddNumberToObject(root, "model_confidence", result->confidence);
    cJSON_AddNumberToObject(root, "turbidity_score", result->turbidity_score);
    cJSON_AddNumberToObject(root, "motion_score", result->motion_score);
    cJSON_AddNumberToObject(root, "floating_score", result->floating_score);
    cJSON_AddNumberToObject(root, "glare_score", result->glare_score);
    cJSON_AddNumberToObject(root, "object_area_pct", result->object_area_pct);
    cJSON_AddNumberToObject(root, "brightness", result->brightness);
    cJSON_AddNumberToObject(root, "fps_capture", (double)result->fps_capture_x10 / 10.0);
    cJSON_AddNumberToObject(root, "fps_stream", (double)result->fps_stream_x10 / 10.0);
    cJSON_AddNumberToObject(root, "fps_ai", (double)result->fps_ai_x10 / 10.0);
#if CONFIG_VISION_NODE_MODE_HIGH_RES_LLM
    cJSON_AddStringToObject(root, "algo_version", "high_res_jpeg_llm_v1");
    cJSON_AddBoolToObject(root, "llm_ready", true);
#else
    cJSON_AddStringToObject(root, "algo_version", "rules_roi_ema_3of5_v1");
#endif
    cJSON_AddStringToObject(root, "reason_zh", result->reason);
    cJSON_AddStringToObject(root, "reason", result->reason);
    return root;
}

static void mqtt_publish_json(const char *topic, cJSON *root)
{
    if (!s_mqtt_connected || s_mqtt == NULL || topic == NULL || root == NULL) {
        return;
    }
    char *text = cJSON_PrintUnformatted(root);
    if (text == NULL) {
        return;
    }
    esp_mqtt_client_publish(s_mqtt, topic, text, 0, 1, 0);
    cJSON_free(text);
}

static void publish_history(const vision_result_t *result)
{
    if (result->risk_level == VISION_RISK_NORMAL) {
        return;
    }
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) return;
    char summary[160];
    snprintf(summary, sizeof(summary), "Vision %s: %s, score=%u",
             risk_level_str(result->risk_level), result->class_name, result->risk_score);
    cJSON_AddStringToObject(root, "summary", summary);
    cJSON_AddStringToObject(root, "summary_zh", result->reason);
    cJSON_AddStringToObject(root, "action", "vision");
    cJSON_AddStringToObject(root, "voice_id", result->risk_level == VISION_RISK_ALARM ? "has_alarm" : "ai_done");
    mqtt_publish_json(s_topic_history, root);
    cJSON_Delete(root);
}

static void mqtt_task(void *arg)
{
    (void)arg;
    vision_risk_level_t last_event_level = VISION_RISK_NORMAL;
    char last_event_class[32] = "";

    while (s_vision_running) {
        vision_result_t result;
        if (xSemaphoreTake(s_result_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            result = s_latest_result;
            xSemaphoreGive(s_result_lock);
        } else {
            memset(&result, 0, sizeof(result));
        }

        if (result.frame_id > 0) {
            cJSON *state = create_result_json(&result);
            mqtt_publish_json(s_topic_state, state);
            cJSON_Delete(state);

            bool changed = result.risk_level != last_event_level ||
                           strcmp(result.class_name, last_event_class) != 0;
            if (changed) {
                cJSON *event = create_result_json(&result);
                mqtt_publish_json(s_topic_event, event);
                cJSON_Delete(event);
                publish_history(&result);
                last_event_level = result.risk_level;
                strlcpy(last_event_class, result.class_name, sizeof(last_event_class));
            }
        }

        for (int waited_ms = 0; s_vision_running && waited_ms < CONFIG_VISION_NODE_MQTT_PERIOD_MS; waited_ms += 100) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    s_mqtt_task = NULL;
    ESP_LOGI(TAG, "vision mqtt task stopped");
    vTaskDelete(NULL);
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)handler_args;
    (void)base;
    (void)event_data;
    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        s_mqtt_connected = true;
        ESP_LOGI(TAG, "MQTT connected");
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_mqtt_connected = false;
        ESP_LOGW(TAG, "MQTT disconnected");
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGW(TAG, "MQTT error");
        break;
    default:
        break;
    }
}

static esp_err_t mqtt_start(void)
{
    if (CONFIG_VISION_NODE_MQTT_BROKER_URI[0] == '\0') {
        ESP_LOGW(TAG, "VISION_NODE_MQTT_BROKER_URI is empty; vision MQTT disabled");
        return ESP_OK;
    }
    if (s_mqtt != NULL) {
        return ESP_OK;
    }

    make_topic(s_topic_state, sizeof(s_topic_state), "vision/state");
    make_topic(s_topic_event, sizeof(s_topic_event), "vision/event");
    make_topic(s_topic_history, sizeof(s_topic_history), "agent/history");

    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = CONFIG_VISION_NODE_MQTT_BROKER_URI,
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
        .credentials.client_id = CONFIG_VISION_NODE_ID,
        .credentials.username = CONFIG_VISION_NODE_MQTT_USERNAME,
        .credentials.authentication.password = CONFIG_VISION_NODE_MQTT_PASSWORD,
    };
    s_mqtt = esp_mqtt_client_init(&cfg);
    ESP_RETURN_ON_FALSE(s_mqtt != NULL, ESP_ERR_NO_MEM, TAG, "mqtt init failed");
    ESP_RETURN_ON_ERROR(esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL),
                        TAG,
                        "mqtt event register failed");
    ESP_RETURN_ON_ERROR(esp_mqtt_client_start(s_mqtt), TAG, "mqtt start failed");
    return ESP_OK;
}

esp_err_t vision_node_start(void)
{
    if (s_vision_running) {
        return ESP_OK;
    }

    s_frame_queue = xQueueCreate(1, sizeof(camera_fb_t *));
    s_result_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_frame_queue != NULL && s_result_lock != NULL, ESP_ERR_NO_MEM, TAG, "queue/lock alloc failed");
    s_vision_running = true;

    vision_result_t boot = {
        .camera_ok = false,
        .ts_ms = esp_timer_get_time() / 1000,
        .risk_level = VISION_RISK_ALARM,
        .risk_score = 100,
    };
    strlcpy(boot.class_name, "camera_booting", sizeof(boot.class_name));
    strlcpy(boot.reason, "Local vision node booting", sizeof(boot.reason));
    s_latest_result = boot;

    ESP_RETURN_ON_ERROR(camera_start(), TAG, "camera start failed");
    if (VISION_NODE_USE_RGB565_CAPTURE) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(vision_model_init());
    }
    if (!CONFIG_VISION_NODE_CAMERA_ONLY_DIAG) {
        ESP_RETURN_ON_ERROR(mqtt_start(), TAG, "mqtt start failed");
    }
    if (!CONFIG_VISION_NODE_CAMERA_ONLY_DIAG && CONFIG_VIDEO_STREAM_ENABLE) {
        ESP_RETURN_ON_ERROR(video_stream_start(CONFIG_VIDEO_STREAM_URI), TAG, "video stream start failed");
    }

    BaseType_t ok = xTaskCreate(camera_task, "vision_camera", 4096, NULL, 6, &s_camera_task);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "camera task create failed");
#if VISION_NODE_USE_RGB565_CAPTURE
    ok = xTaskCreate(vision_task, "vision_detect", 6144, NULL, 4, &s_vision_task);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "vision task create failed");
#endif
    if (!CONFIG_VISION_NODE_CAMERA_ONLY_DIAG) {
        ok = xTaskCreate(mqtt_task, "vision_mqtt", 6144, NULL, 3, &s_mqtt_task);
        ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "mqtt task create failed");
    }

    ESP_LOGI(TAG, "vision node started");
    return ESP_OK;
}

esp_err_t vision_node_stop(void)
{
    if (!s_vision_running) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "stopping vision node");
    s_vision_running = false;

#if CONFIG_VIDEO_STREAM_ENABLE
    if (!CONFIG_VISION_NODE_CAMERA_ONLY_DIAG) {
        video_stream_stop();
    }
#endif

    if (s_frame_queue != NULL) {
        camera_fb_t *fb = NULL;
        (void)xQueueSend(s_frame_queue, &fb, 0);
    }

    if (s_mqtt != NULL) {
        esp_mqtt_client_stop(s_mqtt);
        esp_mqtt_client_destroy(s_mqtt);
        s_mqtt = NULL;
    }
    s_mqtt_connected = false;

    for (int i = 0; i < 100 && (s_camera_task != NULL || s_vision_task != NULL || s_mqtt_task != NULL); i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    if (s_frame_queue != NULL) {
        vQueueDelete(s_frame_queue);
        s_frame_queue = NULL;
    }
    if (s_result_lock != NULL) {
        vSemaphoreDelete(s_result_lock);
        s_result_lock = NULL;
    }
    s_fps_capture_x10 = 0;
    s_fps_stream_x10 = 0;
    s_fps_ai_x10 = 0;
    memset(&s_latest_result, 0, sizeof(s_latest_result));

    ESP_LOGI(TAG, "vision node stopped");
    return ESP_OK;
}

bool vision_node_is_running(void)
{
    return s_vision_running;
}
