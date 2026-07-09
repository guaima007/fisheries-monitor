#include "ui.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_core.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "voice_player.h"

#define UI_COLOR_BG        lv_color_hex(0x06111E)
#define UI_COLOR_BAR       lv_color_hex(0x081A2C)
#define UI_COLOR_CARD      lv_color_hex(0x0B2238)
#define UI_COLOR_BORDER    lv_color_hex(0x1E75A8)
#define UI_COLOR_TEXT      lv_color_hex(0xF2F7FF)
#define UI_COLOR_MUTED     lv_color_hex(0x9CB1C7)
#define UI_COLOR_ACCENT    lv_color_hex(0x22C7F6)
#define UI_COLOR_TEMP      lv_color_hex(0x62A8FF)
#define UI_COLOR_DO        lv_color_hex(0x2DE6B8)
#define UI_COLOR_WATER     lv_color_hex(0x39C5FF)
#define UI_COLOR_DEV       lv_color_hex(0x6CF075)
#define UI_COLOR_GOOD      lv_color_hex(0x67F27A)
#define UI_COLOR_WARN      lv_color_hex(0xFFB84D)
#define UI_COLOR_ALARM     lv_color_hex(0xFF4D4D)

#define TREND_HISTORY_POINTS 900
#define TREND_HOME_POINTS 60
#define TREND_MODAL_POINTS 300
#define TREND_WINDOW_1M 60
#define TREND_WINDOW_5M 300
#define TREND_WINDOW_15M 900
#define TREND_NO_SELECTION UINT16_MAX
#define BOOT_LOGO_PATH "/sdcard/ui/competition_logo.bin"
#define BOOT_STEP_MS 330

static const char *s_tab_titles[] = {"DATA", "CTRL", "SET", "LOG", "SYS"};
static const char *s_boot_lines[] = {
    "LCD Init... OK",
    "Touch Init... OK",
    "ADS1115 Init... OK",
    "DS18B20 Init... OK",
    "Relay Board Init... OK",
    "MQTT Bridge Init...",
    "Agent Link Init...",
    "Safety Rules Load... OK",
    "Aqua Monitor Ready",
};

static void create_screen(void);

static lv_obj_t *s_lbl_title;
static lv_obj_t *s_lbl_uptime;
static lv_obj_t *s_lbl_comm;
static lv_obj_t *s_lbl_temp;
static lv_obj_t *s_lbl_do;
static lv_obj_t *s_lbl_water;
static lv_obj_t *s_lbl_devices;
static lv_obj_t *s_lbl_alarm;
static lv_obj_t *ui_chart_home_mini;
static lv_chart_series_t *s_home_do_series;
static lv_chart_series_t *s_home_temp_series;

static lv_obj_t *s_sw_air;
static lv_obj_t *s_sw_water;
static lv_obj_t *s_sw_auto;
static lv_obj_t *s_lbl_manual_reason;

static lv_obj_t *s_lbl_logs;
static lv_obj_t *s_lbl_system;
static bool s_started;
static bool s_ui_ready;
static lv_obj_t *s_boot_progress;
static lv_obj_t *s_boot_status;
static lv_obj_t *s_boot_log;
static lv_obj_t *s_boot_scan;
static lv_timer_t *s_boot_timer;
static uint8_t *s_boot_logo_storage;
static lv_img_dsc_t s_boot_logo_dsc;
static uint8_t s_boot_step;

typedef enum {
    CONFIG_ITEM_DO_START = 0,
    CONFIG_ITEM_DO_STOP,
    CONFIG_ITEM_WATER_LOW,
    CONFIG_ITEM_TEMP_LOW,
    CONFIG_ITEM_TEMP_HIGH,
    CONFIG_ITEM_AIR_MAX,
    CONFIG_ITEM_WATER_MAX,
    CONFIG_ITEM_COUNT,
} config_item_id_t;

typedef struct {
    const char *title;
    const char *unit;
    uint8_t decimals;
    int16_t min;
    int16_t max;
    int16_t step;
    uint32_t accent_hex;
} config_item_def_t;

static const config_item_def_t s_config_defs[CONFIG_ITEM_COUNT] = {
    [CONFIG_ITEM_DO_START] = {"DO START", "mg/L", 1, 0, 150, 1, 0x2DE6B8},
    [CONFIG_ITEM_DO_STOP] = {"DO STOP", "mg/L", 1, 0, 200, 1, 0x2DE6B8},
    [CONFIG_ITEM_WATER_LOW] = {"LOW LEVEL", "mV", 0, 0, 3300, 50, 0x39C5FF},
    [CONFIG_ITEM_TEMP_LOW] = {"TEMP LOW", "C", 1, 0, 500, 1, 0x62A8FF},
    [CONFIG_ITEM_TEMP_HIGH] = {"TEMP HIGH", "C", 1, 0, 500, 1, 0x62A8FF},
    [CONFIG_ITEM_AIR_MAX] = {"AIR MAX", "s", 0, 10, 600, 10, 0x6CF075},
    [CONFIG_ITEM_WATER_MAX] = {"WATER MAX", "s", 0, 10, 900, 10, 0x6CF075},
};

static lv_obj_t *s_cfg_value_labels[CONFIG_ITEM_COUNT];
static lv_obj_t *s_cfg_status_label;
static lv_obj_t *s_cfg_modal;
static lv_obj_t *s_cfg_modal_title;
static lv_obj_t *s_cfg_arc;
static lv_obj_t *s_cfg_arc_value;
static lv_obj_t *s_cfg_modal_status;
static config_item_id_t s_cfg_active_item = CONFIG_ITEM_DO_START;

static lv_obj_t *ui_cont_trend_modal;
static lv_obj_t *ui_chart_trend_main;
static lv_obj_t *ui_lbl_trend_readout;
static lv_obj_t *ui_btnm_trend_range;
static lv_obj_t *ui_btn_trend_close;
static lv_chart_series_t *s_trend_do_series;
static lv_chart_series_t *s_trend_temp_series;
static lv_chart_cursor_t *s_trend_cursor;
static uint16_t s_trend_window_points = TREND_WINDOW_5M;
static uint16_t s_trend_selected_point = TREND_NO_SELECTION;

typedef struct {
    int64_t timestamp_ms;
    int16_t temp_x10;
    int16_t do_x10;
    bool temperature_valid;
    bool ads_ok;
    app_water_level_t water_level;
    bool low_oxygen_alarm;
    bool temp_low_alarm;
    bool temp_high_alarm;
} trend_sample_t;

static trend_sample_t s_trend_history[TREND_HISTORY_POINTS];
static uint16_t s_trend_write_idx;
static uint16_t s_trend_count;

static void format_fixed(char *buf, size_t len, float value, unsigned decimals)
{
    if (buf == NULL || len == 0) {
        return;
    }
    if (decimals > 3) {
        decimals = 3;
    }

    int scale = 1;
    for (unsigned i = 0; i < decimals; i++) {
        scale *= 10;
    }

    int scaled = (int)(value * scale + (value >= 0.0f ? 0.5f : -0.5f));
    const bool negative = scaled < 0;
    if (negative) {
        scaled = -scaled;
    }

    if (decimals == 0) {
        snprintf(buf, len, "%s%d", negative ? "-" : "", scaled);
        return;
    }
    snprintf(buf, len, "%s%d.%0*d", negative ? "-" : "", scaled / scale, (int)decimals, scaled % scale);
}

static int16_t fixed_x10(float value)
{
    float scaled = value * 10.0f;
    if (scaled > 32767.0f) {
        return 32767;
    }
    if (scaled < -32768.0f) {
        return -32768;
    }
    return (int16_t)(scaled + (scaled >= 0.0f ? 0.5f : -0.5f));
}

static void format_x10(char *buf, size_t len, int16_t value)
{
    if (buf == NULL || len == 0) {
        return;
    }

    int32_t value32 = value;
    const bool negative = value32 < 0;
    int32_t abs_value = negative ? -value32 : value32;
    snprintf(buf, len, "%s%d.%d", negative ? "-" : "", (int)(abs_value / 10), (int)(abs_value % 10));
}

static uint16_t trend_available_points(uint16_t window_points)
{
    uint16_t available = s_trend_count < window_points ? s_trend_count : window_points;
    return available;
}

static bool trend_get_sample_for_chart_point(uint16_t window_points,
                                             uint16_t chart_points,
                                             uint16_t point_id,
                                             bool stretch,
                                             trend_sample_t *out)
{
    uint16_t available = trend_available_points(window_points);
    if (available == 0 || chart_points == 0 || point_id >= chart_points) {
        return false;
    }

    uint16_t sample_offset = 0;
    if (!stretch && available < chart_points) {
        uint16_t blank_points = chart_points - available;
        if (point_id < blank_points) {
            return false;
        }
        sample_offset = point_id - blank_points;
    } else if (available > 1 && chart_points > 1) {
        sample_offset = (uint16_t)(((uint32_t)point_id * (available - 1) + (chart_points - 1) / 2) / (chart_points - 1));
    }

    uint16_t oldest_idx = (s_trend_write_idx + TREND_HISTORY_POINTS - s_trend_count) % TREND_HISTORY_POINTS;
    uint16_t first_visible_offset = s_trend_count - available;
    uint16_t history_idx = (oldest_idx + first_visible_offset + sample_offset) % TREND_HISTORY_POINTS;
    if (out != NULL) {
        *out = s_trend_history[history_idx];
    }
    return true;
}

static const char *trend_alarm_text(const trend_sample_t *sample)
{
    if (sample == NULL) {
        return "NO DATA";
    }
    if (!sample->temperature_valid) {
        return "TEMP ERR";
    }
    if (!sample->ads_ok) {
        return "ADS ERR";
    }
    if (sample->water_level == APP_WATER_LEVEL_LOW) {
        return "LOW LEVEL";
    }
    if (sample->low_oxygen_alarm) {
        return "LOW DO";
    }
    if (sample->temp_low_alarm) {
        return "LOW TEMP";
    }
    if (sample->temp_high_alarm) {
        return "HIGH TEMP";
    }
    return "OK";
}

static void trend_store_sample(const app_state_snapshot_t *state)
{
    trend_sample_t *sample = &s_trend_history[s_trend_write_idx];
    sample->timestamp_ms = state->uptime_ms;
    sample->temp_x10 = fixed_x10(state->temperature_c);
    sample->do_x10 = fixed_x10(state->dissolved_oxygen_mg_l);
    sample->temperature_valid = state->temperature_valid;
    sample->ads_ok = state->ads_ok;
    sample->water_level = state->water_level;
    sample->low_oxygen_alarm = state->low_oxygen_alarm;
    sample->temp_low_alarm = state->temp_low_alarm;
    sample->temp_high_alarm = state->temp_high_alarm;

    s_trend_write_idx = (s_trend_write_idx + 1) % TREND_HISTORY_POINTS;
    if (s_trend_count < TREND_HISTORY_POINTS) {
        s_trend_count++;
    }
}

static void trend_fill_chart(lv_obj_t *chart,
                             lv_chart_series_t *do_series,
                             lv_chart_series_t *temp_series,
                             uint16_t window_points,
                             uint16_t chart_points,
                             bool stretch)
{
    if (chart == NULL || do_series == NULL || temp_series == NULL) {
        return;
    }

    for (uint16_t i = 0; i < chart_points; i++) {
        trend_sample_t sample;
        if (!trend_get_sample_for_chart_point(window_points, chart_points, i, stretch, &sample)) {
            lv_chart_set_value_by_id(chart, do_series, i, LV_CHART_POINT_NONE);
            lv_chart_set_value_by_id(chart, temp_series, i, LV_CHART_POINT_NONE);
            continue;
        }

        lv_chart_set_value_by_id(chart, do_series, i, sample.ads_ok ? sample.do_x10 : LV_CHART_POINT_NONE);
        lv_chart_set_value_by_id(chart, temp_series, i, sample.temperature_valid ? sample.temp_x10 : LV_CHART_POINT_NONE);
    }
    lv_chart_refresh(chart);
}

static void trend_update_readout(uint16_t point_id)
{
    if (ui_lbl_trend_readout == NULL || ui_chart_trend_main == NULL || s_trend_cursor == NULL) {
        return;
    }

    trend_sample_t sample;
    if (!trend_get_sample_for_chart_point(s_trend_window_points, TREND_MODAL_POINTS, point_id, true, &sample)) {
        lv_label_set_text(ui_lbl_trend_readout, "NO DATA");
        lv_chart_set_cursor_point(ui_chart_trend_main, s_trend_cursor, s_trend_do_series, LV_CHART_POINT_NONE);
        return;
    }

    app_state_snapshot_t current;
    app_state_get_snapshot(&current);
    int64_t age_sec = (current.uptime_ms - sample.timestamp_ms) / 1000;
    if (age_sec < 0) {
        age_sec = 0;
    }

    char temp_value[16];
    char do_value[16];
    format_x10(temp_value, sizeof(temp_value), sample.temp_x10);
    format_x10(do_value, sizeof(do_value), sample.do_x10);

    lv_label_set_text_fmt(ui_lbl_trend_readout,
                          "T-%llds  T %sC  DO %smg/L  %s",
                          age_sec,
                          temp_value,
                          do_value,
                          trend_alarm_text(&sample));
    lv_chart_set_cursor_point(ui_chart_trend_main, s_trend_cursor, s_trend_do_series, point_id);
}

static void trend_refresh_home_chart(void)
{
    trend_fill_chart(ui_chart_home_mini, s_home_do_series, s_home_temp_series, TREND_HOME_POINTS, TREND_HOME_POINTS, false);
}

static void trend_refresh_modal_chart(void)
{
    if (ui_chart_trend_main == NULL) {
        return;
    }

    trend_fill_chart(ui_chart_trend_main, s_trend_do_series, s_trend_temp_series, s_trend_window_points, TREND_MODAL_POINTS, true);
    if (s_trend_selected_point == TREND_NO_SELECTION || s_trend_selected_point >= TREND_MODAL_POINTS) {
        uint16_t available = trend_available_points(s_trend_window_points);
        s_trend_selected_point = available > 0 ? TREND_MODAL_POINTS - 1 : TREND_NO_SELECTION;
    }
    trend_update_readout(s_trend_selected_point);
}

static uint16_t trend_point_from_touch(lv_obj_t *chart)
{
    lv_indev_t *indev = lv_indev_get_act();
    if (indev == NULL || chart == NULL) {
        return TREND_NO_SELECTION;
    }

    lv_point_t point;
    lv_area_t area;
    lv_indev_get_point(indev, &point);
    lv_obj_get_content_coords(chart, &area);

    lv_coord_t width = lv_area_get_width(&area);
    if (width <= 1 || point.x < area.x1 || point.x > area.x2) {
        return TREND_NO_SELECTION;
    }

    int32_t rel_x = point.x - area.x1;
    int32_t point_id = (rel_x * (TREND_MODAL_POINTS - 1) + (width - 1) / 2) / (width - 1);
    if (point_id < 0) {
        point_id = 0;
    }
    if (point_id >= TREND_MODAL_POINTS) {
        point_id = TREND_MODAL_POINTS - 1;
    }
    return (uint16_t)point_id;
}

static void trend_main_chart_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_CLICKED && code != LV_EVENT_PRESSING) {
        return;
    }

    uint16_t point_id = trend_point_from_touch(lv_event_get_target(event));
    if (point_id == TREND_NO_SELECTION) {
        return;
    }
    s_trend_selected_point = point_id;
    trend_update_readout(point_id);
}

static void trend_open_cb(lv_event_t *event)
{
    (void)event;
    if (ui_cont_trend_modal == NULL) {
        return;
    }
    lv_obj_clear_flag(ui_cont_trend_modal, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(ui_cont_trend_modal);
    s_trend_selected_point = TREND_NO_SELECTION;
    trend_refresh_modal_chart();
}

static void trend_close_cb(lv_event_t *event)
{
    (void)event;
    if (ui_cont_trend_modal != NULL) {
        lv_obj_add_flag(ui_cont_trend_modal, LV_OBJ_FLAG_HIDDEN);
    }
}

static void trend_range_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    uint16_t btn = lv_btnmatrix_get_selected_btn(lv_event_get_target(event));
    if (btn == LV_BTNMATRIX_BTN_NONE) {
        return;
    }

    if (btn == 0) {
        s_trend_window_points = TREND_WINDOW_1M;
    } else if (btn == 1) {
        s_trend_window_points = TREND_WINDOW_5M;
    } else if (btn == 2) {
        s_trend_window_points = TREND_WINDOW_15M;
    }
    s_trend_selected_point = TREND_NO_SELECTION;
    trend_refresh_modal_chart();
}

static void set_switch_checked(lv_obj_t *sw, bool checked)
{
    if (checked) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(sw, LV_STATE_CHECKED);
    }
}

static void boot_logo_release(void)
{
    free(s_boot_logo_storage);
    s_boot_logo_storage = NULL;
    memset(&s_boot_logo_dsc, 0, sizeof(s_boot_logo_dsc));
}

static bool boot_logo_load(void)
{
    FILE *fp = fopen(BOOT_LOGO_PATH, "rb");
    if (fp == NULL) {
        return false;
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long file_size = ftell(fp);
    if (file_size <= 4 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return false;
    }

    uint8_t *data = malloc((size_t)file_size);
    if (data == NULL) {
        fclose(fp);
        return false;
    }

    size_t read_size = fread(data, 1, (size_t)file_size, fp);
    fclose(fp);
    if (read_size != (size_t)file_size) {
        free(data);
        return false;
    }

    uint32_t header = 0;
    memcpy(&header, data, sizeof(header));
    uint16_t w = (header >> 10) & 0x7FF;
    uint16_t h = (header >> 21) & 0x7FF;
    uint8_t cf = header & 0x1F;
    size_t pixel_size = (size_t)file_size - sizeof(header);
    if (cf != LV_IMG_CF_TRUE_COLOR || w == 0 || h == 0 || pixel_size != (size_t)w * h * sizeof(lv_color_t)) {
        free(data);
        return false;
    }

    boot_logo_release();
    s_boot_logo_storage = data;
    s_boot_logo_dsc.header.cf = cf;
    s_boot_logo_dsc.header.w = w;
    s_boot_logo_dsc.header.h = h;
    s_boot_logo_dsc.data_size = (uint32_t)pixel_size;
    s_boot_logo_dsc.data = data + sizeof(header);
    return true;
}

static void boot_scan_set_x_cb(void *obj, int32_t x)
{
    lv_obj_set_x((lv_obj_t *)obj, (lv_coord_t)x);
}

static void boot_append_log(uint8_t step)
{
    if (s_boot_log == NULL) {
        return;
    }

    char text[160] = {0};
    uint8_t line_count = sizeof(s_boot_lines) / sizeof(s_boot_lines[0]);
    if (step >= line_count) {
        step = line_count - 1;
    }
    uint8_t start = step > 2 ? step - 2 : 0;
    for (uint8_t i = start; i <= step; i++) {
        strncat(text, "> ", sizeof(text) - strlen(text) - 1);
        strncat(text, s_boot_lines[i], sizeof(text) - strlen(text) - 1);
        if (i != step) {
            strncat(text, "\n", sizeof(text) - strlen(text) - 1);
        }
    }
    lv_label_set_text(s_boot_log, text);
}

static void boot_timer_cb(lv_timer_t *timer)
{
    uint8_t line_count = sizeof(s_boot_lines) / sizeof(s_boot_lines[0]);
    if (s_boot_step < line_count) {
        int32_t progress = ((int32_t)s_boot_step + 1) * 100 / line_count;
        lv_bar_set_value(s_boot_progress, progress, LV_ANIM_ON);
        lv_label_set_text_fmt(s_boot_status, "BOOT %ld%%", (long)progress);
        boot_append_log(s_boot_step);
        s_boot_step++;
        return;
    }

    lv_timer_del(timer);
    s_boot_timer = NULL;
    lv_anim_del(s_boot_scan, boot_scan_set_x_cb);
    create_screen();
    boot_logo_release();
}

static void boot_add_grid_line(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h)
{
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_set_pos(line, x, y);
    lv_obj_set_size(line, w, h);
    lv_obj_set_style_bg_color(line, UI_COLOR_ACCENT, 0);
    lv_obj_set_style_bg_opa(line, 28, 0);
    lv_obj_set_style_border_width(line, 0, 0);
    lv_obj_set_style_radius(line, 0, 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE);
}

static void create_boot_screen(void)
{
    s_ui_ready = false;
    s_boot_step = 0;

    lv_obj_t *screen = lv_scr_act();
    lv_obj_clean(screen);
    lv_obj_set_style_bg_color(screen, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    for (lv_coord_t x = 0; x <= 320; x += 32) {
        boot_add_grid_line(screen, x, 0, 1, 240);
    }
    for (lv_coord_t y = 0; y <= 240; y += 24) {
        boot_add_grid_line(screen, 0, y, 320, 1);
    }

    s_boot_scan = lv_obj_create(screen);
    lv_obj_set_pos(s_boot_scan, -72, 0);
    lv_obj_set_size(s_boot_scan, 38, 240);
    lv_obj_set_style_bg_color(s_boot_scan, UI_COLOR_ACCENT, 0);
    lv_obj_set_style_bg_opa(s_boot_scan, 35, 0);
    lv_obj_set_style_border_width(s_boot_scan, 0, 0);
    lv_obj_set_style_radius(s_boot_scan, 0, 0);
    lv_obj_clear_flag(s_boot_scan, LV_OBJ_FLAG_SCROLLABLE);

    lv_anim_t scan_anim;
    lv_anim_init(&scan_anim);
    lv_anim_set_var(&scan_anim, s_boot_scan);
    lv_anim_set_exec_cb(&scan_anim, boot_scan_set_x_cb);
    lv_anim_set_values(&scan_anim, -72, 354);
    lv_anim_set_time(&scan_anim, 1800);
    lv_anim_set_repeat_count(&scan_anim, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&scan_anim);

    lv_obj_t *logo_glow = lv_obj_create(screen);
    lv_obj_set_pos(logo_glow, 27, 57);
    lv_obj_set_size(logo_glow, 266, 58);
    lv_obj_set_style_bg_color(logo_glow, UI_COLOR_ACCENT, 0);
    lv_obj_set_style_bg_opa(logo_glow, 18, 0);
    lv_obj_set_style_border_width(logo_glow, 0, 0);
    lv_obj_set_style_radius(logo_glow, 10, 0);
    lv_obj_clear_flag(logo_glow, LV_OBJ_FLAG_SCROLLABLE);

    if (boot_logo_load()) {
        lv_obj_t *logo = lv_img_create(screen);
        lv_img_set_src(logo, &s_boot_logo_dsc);
        lv_obj_align(logo, LV_ALIGN_TOP_MID, 0, 54);
    } else {
        lv_obj_t *fallback = lv_label_create(screen);
        lv_label_set_text(fallback, "9th AI FOR DESIGN");
        lv_obj_set_style_text_color(fallback, UI_COLOR_ACCENT, 0);
        lv_obj_set_style_text_font(fallback, &lv_font_montserrat_14, 0);
        lv_obj_align(fallback, LV_ALIGN_TOP_MID, 0, 70);
    }

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "AQUA MONITOR");
    lv_obj_set_style_text_color(title, UI_COLOR_DO, 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 132);

    lv_obj_t *subtitle = lv_label_create(screen);
    lv_label_set_text(subtitle, "Fisheries AI terminal booting");
    lv_obj_set_style_text_color(subtitle, UI_COLOR_MUTED, 0);
    lv_obj_align(subtitle, LV_ALIGN_TOP_MID, 0, 158);

    s_boot_progress = lv_bar_create(screen);
    lv_obj_set_pos(s_boot_progress, 42, 176);
    lv_obj_set_size(s_boot_progress, 236, 10);
    lv_bar_set_range(s_boot_progress, 0, 100);
    lv_bar_set_value(s_boot_progress, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_boot_progress, UI_COLOR_CARD, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_boot_progress, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_boot_progress, UI_COLOR_DO, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_boot_progress, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_border_width(s_boot_progress, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_boot_progress, UI_COLOR_ACCENT, LV_PART_MAIN);
    lv_obj_set_style_anim_time(s_boot_progress, 220, LV_PART_MAIN);

    s_boot_status = lv_label_create(screen);
    lv_label_set_text(s_boot_status, "BOOT 0%");
    lv_obj_set_style_text_color(s_boot_status, UI_COLOR_ACCENT, 0);
    lv_obj_align(s_boot_status, LV_ALIGN_TOP_MID, 0, 190);

    s_boot_log = lv_label_create(screen);
    lv_obj_set_pos(s_boot_log, 24, 207);
    lv_obj_set_size(s_boot_log, 272, 28);
    lv_label_set_long_mode(s_boot_log, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_color(s_boot_log, UI_COLOR_MUTED, 0);
    lv_obj_set_style_text_font(s_boot_log, &lv_font_montserrat_14, 0);
    lv_label_set_text(s_boot_log, "> Boot sequence start");

    s_boot_timer = lv_timer_create(boot_timer_cb, BOOT_STEP_MS, NULL);
    lv_timer_ready(s_boot_timer);
}

static lv_obj_t *add_label(lv_obj_t *parent, const char *text)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
    return label;
}

static void style_dark_container(lv_obj_t *obj)
{
    lv_obj_set_style_bg_color(obj, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 4, 0);
    lv_obj_set_style_pad_gap(obj, 4, 0);
}

static void style_card(lv_obj_t *card)
{
    lv_obj_set_style_bg_color(card, UI_COLOR_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 6, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(card, 5, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
}

static lv_obj_t *make_bar(lv_obj_t *parent, lv_coord_t height)
{
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, height);
    lv_obj_set_style_bg_color(bar, UI_COLOR_BAR, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 3, 0);
    lv_obj_set_style_pad_column(bar, 4, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return bar;
}

static lv_obj_t *make_metric_card(lv_obj_t *parent,
                                  const char *title,
                                  lv_color_t accent,
                                  lv_obj_t **value_out)
{
    lv_obj_t *card = lv_obj_create(parent);
    style_card(card);
    lv_obj_set_style_min_height(card, 38, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 1, 0);

    lv_obj_t *name = lv_label_create(card);
    lv_label_set_text(name, title);
    lv_obj_set_style_text_color(name, accent, 0);
    lv_obj_set_width(name, LV_PCT(100));

    lv_obj_t *value = lv_label_create(card);
    lv_obj_set_style_text_color(value, UI_COLOR_TEXT, 0);
    lv_label_set_long_mode(value, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(value, LV_PCT(100));
    lv_obj_set_flex_grow(value, 1);
    lv_label_set_text(value, "--");
    if (value_out != NULL) {
        *value_out = value;
    }
    return card;
}

static lv_obj_t *make_text_card(lv_obj_t *parent, lv_obj_t **label_out, const char *text)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, LV_PCT(100), LV_SIZE_CONTENT);
    style_card(card);
    *label_out = add_label(card, text);
    return card;
}

static void style_switch(lv_obj_t *sw)
{
    lv_obj_set_style_bg_color(sw, UI_COLOR_BORDER, 0);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(sw, UI_COLOR_GOOD, LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, UI_COLOR_TEXT, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_border_width(sw, 0, LV_PART_KNOB);
}

static lv_obj_t *make_switch_card(lv_obj_t *parent, const char *title, bool checked)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, LV_PCT(100), LV_SIZE_CONTENT);
    style_card(card);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(card, 8, 0);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *name = lv_label_create(card);
    lv_label_set_text(name, title);
    lv_obj_set_style_text_color(name, UI_COLOR_TEXT, 0);
    lv_obj_set_flex_grow(name, 1);

    lv_obj_t *sw = lv_switch_create(card);
    lv_obj_set_size(sw, 42, 22);
    style_switch(sw);
    if (checked) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    return sw;
}

static void air_switch_cb(lv_event_t *event)
{
    bool on = lv_obj_has_state(lv_event_get_target(event), LV_STATE_CHECKED);
    char reason[64] = {0};
    esp_err_t err = control_request_air(on, CONTROL_SOURCE_UI, reason, sizeof(reason));
    if (err == ESP_OK) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_play(on ? VOICE_PROMPT_AIR_ON_OK : VOICE_PROMPT_AIR_OFF_OK));
    }
    lv_label_set_text_fmt(s_lbl_manual_reason, "Air: %s", err == ESP_OK ? reason : "failed");
}

static void water_switch_cb(lv_event_t *event)
{
    bool on = lv_obj_has_state(lv_event_get_target(event), LV_STATE_CHECKED);
    char reason[64] = {0};
    esp_err_t err = control_request_water(on, CONTROL_SOURCE_UI, reason, sizeof(reason));
    if (err != ESP_OK) {
        lv_obj_clear_state(s_sw_water, LV_STATE_CHECKED);
        if (on && strcmp(reason, "low water protection") == 0) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_play(VOICE_PROMPT_WATER_LOW_REJECT));
        }
    } else {
        ESP_ERROR_CHECK_WITHOUT_ABORT(voice_player_play(on ? VOICE_PROMPT_WATER_ON_OK : VOICE_PROMPT_WATER_OFF_OK));
    }
    lv_label_set_text_fmt(s_lbl_manual_reason, "Water: %s", err == ESP_OK ? reason : "failed");
}

static void auto_switch_cb(lv_event_t *event)
{
    bool auto_mode = lv_obj_has_state(lv_event_get_target(event), LV_STATE_CHECKED);
    control_set_mode(auto_mode, CONTROL_SOURCE_UI);
    lv_label_set_text_fmt(s_lbl_manual_reason, "Mode: %s", auto_mode ? "AUTO" : "MANUAL");
}

static int16_t config_get_raw_value(config_item_id_t item, const app_config_t *cfg)
{
    switch (item) {
    case CONFIG_ITEM_DO_START:
        return fixed_x10(cfg->dissolved_oxygen_start_mg_l);
    case CONFIG_ITEM_DO_STOP:
        return fixed_x10(cfg->dissolved_oxygen_stop_mg_l);
    case CONFIG_ITEM_WATER_LOW:
        return (int16_t)cfg->water_low_mv;
    case CONFIG_ITEM_TEMP_LOW:
        return fixed_x10(cfg->temp_low_c);
    case CONFIG_ITEM_TEMP_HIGH:
        return fixed_x10(cfg->temp_high_c);
    case CONFIG_ITEM_AIR_MAX:
        return (int16_t)(cfg->air_max_run_ms / 1000);
    case CONFIG_ITEM_WATER_MAX:
        return (int16_t)(cfg->water_max_run_ms / 1000);
    default:
        return 0;
    }
}

static void config_set_raw_value(config_item_id_t item, int16_t raw, app_config_t *cfg)
{
    switch (item) {
    case CONFIG_ITEM_DO_START:
        cfg->dissolved_oxygen_start_mg_l = raw / 10.0f;
        break;
    case CONFIG_ITEM_DO_STOP:
        cfg->dissolved_oxygen_stop_mg_l = raw / 10.0f;
        break;
    case CONFIG_ITEM_WATER_LOW:
        cfg->water_low_mv = raw;
        cfg->water_normal_mv = cfg->water_low_mv + 1000.0f;
        break;
    case CONFIG_ITEM_TEMP_LOW:
        cfg->temp_low_c = raw / 10.0f;
        break;
    case CONFIG_ITEM_TEMP_HIGH:
        cfg->temp_high_c = raw / 10.0f;
        break;
    case CONFIG_ITEM_AIR_MAX:
        cfg->air_max_run_ms = raw * 1000;
        break;
    case CONFIG_ITEM_WATER_MAX:
        cfg->water_max_run_ms = raw * 1000;
        break;
    default:
        break;
    }
}

static void config_format_value(config_item_id_t item, int16_t raw, char *buf, size_t len)
{
    const config_item_def_t *def = &s_config_defs[item];
    if (def->decimals == 0) {
        snprintf(buf, len, "%d %s", raw, def->unit);
        return;
    }

    char value[16];
    format_x10(value, sizeof(value), raw);
    snprintf(buf, len, "%s %s", value, def->unit);
}

static void config_update_cards(void)
{
    app_config_t cfg;
    app_config_get(&cfg);

    for (int i = 0; i < CONFIG_ITEM_COUNT; i++) {
        if (s_cfg_value_labels[i] == NULL) {
            continue;
        }
        char value[24];
        config_format_value((config_item_id_t)i, config_get_raw_value((config_item_id_t)i, &cfg), value, sizeof(value));
        lv_label_set_text(s_cfg_value_labels[i], value);
    }
}

static void config_update_modal_value(void)
{
    if (s_cfg_arc == NULL || s_cfg_arc_value == NULL) {
        return;
    }

    char value[24];
    config_format_value(s_cfg_active_item, lv_arc_get_value(s_cfg_arc), value, sizeof(value));
    lv_label_set_text(s_cfg_arc_value, value);
}

static void config_open_item(config_item_id_t item)
{
    if (s_cfg_modal == NULL || s_cfg_arc == NULL || s_cfg_modal_title == NULL) {
        return;
    }

    app_config_t cfg;
    app_config_get(&cfg);

    s_cfg_active_item = item;
    const config_item_def_t *def = &s_config_defs[item];
    lv_label_set_text(s_cfg_modal_title, def->title);
    lv_arc_set_range(s_cfg_arc, def->min, def->max);
    lv_arc_set_value(s_cfg_arc, config_get_raw_value(item, &cfg));
    lv_obj_set_style_arc_color(s_cfg_arc, lv_color_hex(def->accent_hex), LV_PART_INDICATOR);
    lv_label_set_text(s_cfg_modal_status, "Adjust, then SAVE");
    config_update_modal_value();

    lv_obj_clear_flag(s_cfg_modal, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_cfg_modal);
}

static void config_card_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    config_open_item((config_item_id_t)(uintptr_t)lv_event_get_user_data(event));
}

static void config_arc_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED) {
        config_update_modal_value();
    }
}

static void config_nudge_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || s_cfg_arc == NULL) {
        return;
    }

    int direction = (int)(intptr_t)lv_event_get_user_data(event);
    const config_item_def_t *def = &s_config_defs[s_cfg_active_item];
    int value = lv_arc_get_value(s_cfg_arc) + direction * def->step;
    if (value < def->min) {
        value = def->min;
    } else if (value > def->max) {
        value = def->max;
    }

    lv_arc_set_value(s_cfg_arc, value);
    config_update_modal_value();
}

static void config_close_cb(lv_event_t *event)
{
    (void)event;
    if (s_cfg_modal != NULL) {
        lv_obj_add_flag(s_cfg_modal, LV_OBJ_FLAG_HIDDEN);
    }
}

static void config_save_detail_cb(lv_event_t *event)
{
    (void)event;
    if (s_cfg_arc == NULL) {
        return;
    }

    app_config_t cfg;
    app_config_get(&cfg);
    config_set_raw_value(s_cfg_active_item, lv_arc_get_value(s_cfg_arc), &cfg);
    if (app_config_set(&cfg) == ESP_OK) {
        lv_label_set_text(s_cfg_modal_status, "Saved");
        if (s_cfg_status_label != NULL) {
            lv_label_set_text(s_cfg_status_label, "Saved");
        }
        config_update_cards();
    } else {
        lv_label_set_text(s_cfg_modal_status, "Invalid config");
        if (s_cfg_status_label != NULL) {
            lv_label_set_text(s_cfg_status_label, "Invalid config");
        }
    }
}

static lv_obj_t *make_config_card(lv_obj_t *parent, config_item_id_t item)
{
    const config_item_def_t *def = &s_config_defs[item];
    lv_obj_t *card = lv_obj_create(parent);
    style_card(card);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0A2134), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(def->accent_hex), 0);
    lv_obj_set_style_pad_all(card, 5, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 2, 0);
    lv_obj_add_event_cb(card, config_card_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)item);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, def->title);
    lv_obj_set_width(title, LV_PCT(100));
    lv_obj_set_style_text_color(title, lv_color_hex(def->accent_hex), 0);

    lv_obj_t *value = lv_label_create(card);
    lv_obj_set_width(value, LV_PCT(100));
    lv_obj_set_style_text_color(value, UI_COLOR_TEXT, 0);
    lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
    s_cfg_value_labels[item] = value;

    return card;
}

static void build_realtime_tab(lv_obj_t *tab)
{
    style_dark_container(tab);
    static lv_coord_t col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static lv_coord_t row_dsc[] = {42, 40, 50, LV_GRID_TEMPLATE_LAST};
    lv_obj_set_grid_dsc_array(tab, col_dsc, row_dsc);
    lv_obj_set_style_pad_column(tab, 4, 0);
    lv_obj_set_style_pad_row(tab, 4, 0);

    s_lbl_alarm = lv_label_create(tab);
    lv_obj_add_flag(s_lbl_alarm, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_color(s_lbl_alarm, UI_COLOR_GOOD, 0);
    lv_label_set_text(s_lbl_alarm, "ALARM: NONE");

    lv_obj_t *card_temp = make_metric_card(tab, "TEMP", UI_COLOR_TEMP, &s_lbl_temp);
    lv_obj_set_grid_cell(card_temp, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 0, 1);
    lv_obj_t *card_do = make_metric_card(tab, "DO", UI_COLOR_DO, &s_lbl_do);
    lv_obj_set_grid_cell(card_do, LV_GRID_ALIGN_STRETCH, 1, 1, LV_GRID_ALIGN_STRETCH, 0, 1);
    lv_obj_t *card_water = make_metric_card(tab, "LEVEL", UI_COLOR_WATER, &s_lbl_water);
    lv_obj_set_grid_cell(card_water, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 1, 1);
    lv_obj_t *card_dev = make_metric_card(tab, "DEVICE", UI_COLOR_DEV, &s_lbl_devices);
    lv_obj_set_grid_cell(card_dev, LV_GRID_ALIGN_STRETCH, 1, 1, LV_GRID_ALIGN_STRETCH, 1, 1);

    ui_chart_home_mini = lv_chart_create(tab);
    lv_obj_set_size(ui_chart_home_mini, LV_PCT(100), 46);
    style_card(ui_chart_home_mini);
    lv_obj_add_flag(ui_chart_home_mini, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_grid_cell(ui_chart_home_mini, LV_GRID_ALIGN_STRETCH, 0, 2, LV_GRID_ALIGN_CENTER, 2, 1);
    lv_chart_set_type(ui_chart_home_mini, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(ui_chart_home_mini, TREND_HOME_POINTS);
    lv_chart_set_range(ui_chart_home_mini, LV_CHART_AXIS_PRIMARY_Y, 0, 300);
    lv_chart_set_div_line_count(ui_chart_home_mini, 3, 5);
    lv_obj_set_style_pad_all(ui_chart_home_mini, 3, 0);
    lv_obj_set_style_line_color(ui_chart_home_mini, lv_color_hex(0x31516B), LV_PART_MAIN);
    lv_obj_set_style_size(ui_chart_home_mini, 0, LV_PART_INDICATOR);
    lv_obj_add_event_cb(ui_chart_home_mini, trend_open_cb, LV_EVENT_CLICKED, NULL);
    s_home_do_series = lv_chart_add_series(ui_chart_home_mini, UI_COLOR_DO, LV_CHART_AXIS_PRIMARY_Y);
    s_home_temp_series = lv_chart_add_series(ui_chart_home_mini, UI_COLOR_TEMP, LV_CHART_AXIS_PRIMARY_Y);
}

static void build_manual_tab(lv_obj_t *tab)
{
    style_dark_container(tab);
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tab, 8, 0);

    s_sw_air = make_switch_card(tab, "AIR PUMP", false);
    lv_obj_add_event_cb(s_sw_air, air_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_sw_water = make_switch_card(tab, "WATER PUMP", false);
    lv_obj_add_event_cb(s_sw_water, water_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_sw_auto = make_switch_card(tab, "AUTO MODE", true);
    lv_obj_add_event_cb(s_sw_auto, auto_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    make_text_card(tab, &s_lbl_manual_reason, "READY");
}

static void build_config_tab(lv_obj_t *tab)
{
    style_dark_container(tab);
    lv_obj_set_scrollbar_mode(tab, LV_SCROLLBAR_MODE_AUTO);

    static lv_coord_t col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static lv_coord_t row_dsc[] = {44, 44, 44, 44, 22, LV_GRID_TEMPLATE_LAST};
    lv_obj_set_grid_dsc_array(tab, col_dsc, row_dsc);
    lv_obj_set_style_pad_column(tab, 4, 0);
    lv_obj_set_style_pad_row(tab, 4, 0);

    for (int i = 0; i < CONFIG_ITEM_COUNT; i++) {
        lv_obj_t *card = make_config_card(tab, (config_item_id_t)i);
        lv_obj_set_grid_cell(card,
                             LV_GRID_ALIGN_STRETCH,
                             i % 2,
                             1,
                             LV_GRID_ALIGN_STRETCH,
                             i / 2,
                             1);
    }

    s_cfg_status_label = lv_label_create(tab);
    lv_obj_set_width(s_cfg_status_label, LV_PCT(100));
    lv_label_set_long_mode(s_cfg_status_label, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_cfg_status_label, "Tap a block to edit");
    lv_obj_set_style_text_color(s_cfg_status_label, UI_COLOR_MUTED, 0);
    lv_obj_set_grid_cell(s_cfg_status_label, LV_GRID_ALIGN_STRETCH, 0, 2, LV_GRID_ALIGN_CENTER, 4, 1);

    config_update_cards();
}

static void build_logs_tab(lv_obj_t *tab)
{
    style_dark_container(tab);
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tab, 8, 0);
    make_text_card(tab, &s_lbl_logs, "No logs");
}

static void build_system_tab(lv_obj_t *tab)
{
    style_dark_container(tab);
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tab, 8, 0);
    make_text_card(tab, &s_lbl_system, "System starting");
}

static void tab_changed_cb(lv_event_t *event)
{
    lv_obj_t *tabview = lv_event_get_target(event);
    uint16_t index = lv_tabview_get_tab_act(tabview);
    if (index < (uint16_t)(sizeof(s_tab_titles) / sizeof(s_tab_titles[0]))) {
        lv_label_set_text(s_lbl_title, s_tab_titles[index]);
    }
}

static lv_obj_t *make_modal_button(lv_obj_t *parent, const char *text, lv_color_t bg, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_style_bg_color(btn, bg, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 8, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, UI_COLOR_BG, 0);
    lv_obj_center(label);
    return btn;
}

static void build_config_modal(lv_obj_t *parent)
{
    s_cfg_modal = lv_obj_create(parent);
    lv_obj_set_size(s_cfg_modal, 320, 240);
    lv_obj_set_pos(s_cfg_modal, 0, 0);
    lv_obj_add_flag(s_cfg_modal, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_cfg_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_cfg_modal, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_cfg_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_cfg_modal, 0, 0);
    lv_obj_set_style_radius(s_cfg_modal, 0, 0);
    lv_obj_set_style_pad_all(s_cfg_modal, 0, 0);

    lv_obj_t *header = make_bar(s_cfg_modal, 28);
    lv_obj_set_style_bg_color(header, lv_color_hex(0x14191E), 0);
    lv_obj_set_pos(header, 0, 0);
    lv_obj_set_width(header, 320);

    s_cfg_modal_title = lv_label_create(header);
    lv_label_set_text(s_cfg_modal_title, "PARAM");
    lv_obj_set_style_text_color(s_cfg_modal_title, UI_COLOR_ACCENT, 0);

    lv_obj_t *close_btn = make_modal_button(header, "X", UI_COLOR_CARD, config_close_cb, NULL);
    lv_obj_set_size(close_btn, 30, 22);

    lv_obj_t *arc_group = lv_obj_create(s_cfg_modal);
    lv_obj_set_size(arc_group, 160, 150);
    lv_obj_set_pos(arc_group, 80, 32);
    lv_obj_clear_flag(arc_group, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(arc_group, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(arc_group, 0, 0);
    lv_obj_set_style_pad_all(arc_group, 0, 0);

    s_cfg_arc = lv_arc_create(arc_group);
    lv_obj_set_size(s_cfg_arc, 142, 142);
    lv_obj_center(s_cfg_arc);
    lv_arc_set_bg_angles(s_cfg_arc, 135, 45);
    lv_arc_set_rotation(s_cfg_arc, 0);
    lv_arc_set_range(s_cfg_arc, 0, 100);
    lv_arc_set_value(s_cfg_arc, 50);
    lv_obj_set_style_bg_color(s_cfg_arc, lv_color_hex(0x1E232D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cfg_arc, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_cfg_arc, lv_color_hex(0x0F1215), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_cfg_arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_cfg_arc, UI_COLOR_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s_cfg_arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_cfg_arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_add_event_cb(s_cfg_arc, config_arc_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_cfg_arc_value = lv_label_create(arc_group);
    lv_obj_set_width(s_cfg_arc_value, 118);
    lv_label_set_long_mode(s_cfg_arc_value, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_cfg_arc_value, "--");
    lv_obj_set_style_text_color(s_cfg_arc_value, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_align(s_cfg_arc_value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_cfg_arc_value);

    lv_obj_t *minus_btn = make_modal_button(s_cfg_modal, "-", UI_COLOR_BORDER, config_nudge_cb, (void *)(intptr_t)-1);
    lv_obj_set_size(minus_btn, 48, 34);
    lv_obj_set_pos(minus_btn, 34, 184);

    lv_obj_t *save_btn = make_modal_button(s_cfg_modal, "SAVE", UI_COLOR_ACCENT, config_save_detail_cb, NULL);
    lv_obj_set_size(save_btn, 96, 34);
    lv_obj_set_pos(save_btn, 112, 184);

    lv_obj_t *plus_btn = make_modal_button(s_cfg_modal, "+", UI_COLOR_BORDER, config_nudge_cb, (void *)(intptr_t)1);
    lv_obj_set_size(plus_btn, 48, 34);
    lv_obj_set_pos(plus_btn, 238, 184);

    s_cfg_modal_status = lv_label_create(s_cfg_modal);
    lv_obj_set_width(s_cfg_modal_status, 304);
    lv_obj_set_pos(s_cfg_modal_status, 8, 222);
    lv_label_set_long_mode(s_cfg_modal_status, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_cfg_modal_status, "Adjust, then SAVE");
    lv_obj_set_style_text_color(s_cfg_modal_status, UI_COLOR_MUTED, 0);
    lv_obj_set_style_text_align(s_cfg_modal_status, LV_TEXT_ALIGN_CENTER, 0);
}

static void build_trend_modal(lv_obj_t *parent)
{
    static const char *range_map[] = {"1m", "5m", "15m", ""};

    ui_cont_trend_modal = lv_obj_create(parent);
    lv_obj_set_size(ui_cont_trend_modal, 320, 240);
    lv_obj_set_pos(ui_cont_trend_modal, 0, 0);
    lv_obj_add_flag(ui_cont_trend_modal, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(ui_cont_trend_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(ui_cont_trend_modal, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(ui_cont_trend_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui_cont_trend_modal, 0, 0);
    lv_obj_set_style_radius(ui_cont_trend_modal, 0, 0);
    lv_obj_set_style_pad_all(ui_cont_trend_modal, 0, 0);

    lv_obj_t *title = lv_label_create(ui_cont_trend_modal);
    lv_label_set_text(title, "TREND ANALYSIS");
    lv_obj_set_style_text_color(title, UI_COLOR_ACCENT, 0);
    lv_obj_set_pos(title, 8, 7);

    ui_btn_trend_close = lv_btn_create(ui_cont_trend_modal);
    lv_obj_set_size(ui_btn_trend_close, 30, 24);
    lv_obj_set_pos(ui_btn_trend_close, 284, 2);
    lv_obj_set_style_bg_color(ui_btn_trend_close, UI_COLOR_CARD, 0);
    lv_obj_set_style_bg_opa(ui_btn_trend_close, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui_btn_trend_close, 1, 0);
    lv_obj_set_style_border_color(ui_btn_trend_close, UI_COLOR_BORDER, 0);
    lv_obj_set_style_shadow_width(ui_btn_trend_close, 0, 0);
    lv_obj_add_event_cb(ui_btn_trend_close, trend_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *close_label = lv_label_create(ui_btn_trend_close);
    lv_label_set_text(close_label, "X");
    lv_obj_set_style_text_color(close_label, UI_COLOR_TEXT, 0);
    lv_obj_center(close_label);

    ui_chart_trend_main = lv_chart_create(ui_cont_trend_modal);
    lv_obj_set_size(ui_chart_trend_main, 300, 145);
    lv_obj_set_pos(ui_chart_trend_main, 10, 34);
    style_card(ui_chart_trend_main);
    lv_obj_add_flag(ui_chart_trend_main, LV_OBJ_FLAG_CLICKABLE);
    lv_chart_set_type(ui_chart_trend_main, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(ui_chart_trend_main, TREND_MODAL_POINTS);
    lv_chart_set_range(ui_chart_trend_main, LV_CHART_AXIS_PRIMARY_Y, 0, 300);
    lv_chart_set_div_line_count(ui_chart_trend_main, 5, 7);
    lv_obj_set_style_line_color(ui_chart_trend_main, lv_color_hex(0x31516B), LV_PART_MAIN);
    lv_obj_set_style_size(ui_chart_trend_main, 2, LV_PART_INDICATOR);
    s_trend_do_series = lv_chart_add_series(ui_chart_trend_main, UI_COLOR_DO, LV_CHART_AXIS_PRIMARY_Y);
    s_trend_temp_series = lv_chart_add_series(ui_chart_trend_main, UI_COLOR_TEMP, LV_CHART_AXIS_PRIMARY_Y);
    s_trend_cursor = lv_chart_add_cursor(ui_chart_trend_main, UI_COLOR_WARN, LV_DIR_VER);
    lv_obj_add_event_cb(ui_chart_trend_main, trend_main_chart_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(ui_chart_trend_main, trend_main_chart_cb, LV_EVENT_PRESSING, NULL);

    ui_btnm_trend_range = lv_btnmatrix_create(ui_cont_trend_modal);
    lv_obj_set_size(ui_btnm_trend_range, 160, 24);
    lv_obj_set_pos(ui_btnm_trend_range, 80, 184);
    lv_btnmatrix_set_map(ui_btnm_trend_range, range_map);
    lv_btnmatrix_set_one_checked(ui_btnm_trend_range, true);
    lv_btnmatrix_set_btn_ctrl_all(ui_btnm_trend_range,
                                  LV_BTNMATRIX_CTRL_CHECKABLE | LV_BTNMATRIX_CTRL_CLICK_TRIG |
                                      LV_BTNMATRIX_CTRL_NO_REPEAT);
    lv_btnmatrix_set_selected_btn(ui_btnm_trend_range, 1);
    lv_btnmatrix_set_btn_ctrl(ui_btnm_trend_range, 1, LV_BTNMATRIX_CTRL_CHECKED);
    lv_obj_set_style_bg_color(ui_btnm_trend_range, UI_COLOR_CARD, 0);
    lv_obj_set_style_bg_opa(ui_btnm_trend_range, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui_btnm_trend_range, 1, 0);
    lv_obj_set_style_border_color(ui_btnm_trend_range, UI_COLOR_BORDER, 0);
    lv_obj_set_style_text_color(ui_btnm_trend_range, UI_COLOR_MUTED, LV_PART_ITEMS);
    lv_obj_set_style_text_color(ui_btnm_trend_range, UI_COLOR_ACCENT, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(ui_btnm_trend_range, lv_color_hex(0x0D2D48), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_add_event_cb(ui_btnm_trend_range, trend_range_cb, LV_EVENT_VALUE_CHANGED, NULL);

    ui_lbl_trend_readout = lv_label_create(ui_cont_trend_modal);
    lv_obj_set_width(ui_lbl_trend_readout, 304);
    lv_obj_set_pos(ui_lbl_trend_readout, 8, 216);
    lv_label_set_long_mode(ui_lbl_trend_readout, LV_LABEL_LONG_DOT);
    lv_label_set_text(ui_lbl_trend_readout, "NO DATA");
    lv_obj_set_style_text_color(ui_lbl_trend_readout, UI_COLOR_TEXT, 0);
}

static void create_screen(void)
{
    lv_obj_t *screen = lv_scr_act();
    lv_obj_clean(screen);
    lv_obj_set_style_bg_color(screen, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(screen, UI_COLOR_TEXT, 0);

    lv_obj_t *root = lv_obj_create(screen);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(root, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_style_radius(root, 0, 0);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_pad_gap(root, 0, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *top = make_bar(root, 24);
    s_lbl_uptime = lv_label_create(top);
    lv_label_set_text(s_lbl_uptime, "UP 0s");
    lv_obj_set_style_text_color(s_lbl_uptime, UI_COLOR_TEXT, 0);

    s_lbl_title = lv_label_create(top);
    lv_label_set_text(s_lbl_title, s_tab_titles[0]);
    lv_obj_set_style_text_color(s_lbl_title, UI_COLOR_TEXT, 0);

    s_lbl_comm = lv_label_create(top);
    lv_label_set_text(s_lbl_comm, "WiFi OFF AI OFF");
    lv_obj_set_style_text_color(s_lbl_comm, UI_COLOR_MUTED, 0);

    lv_obj_t *brand = make_bar(root, 22);
    lv_obj_set_style_bg_color(brand, UI_COLOR_BG, 0);
    lv_obj_set_style_border_width(brand, 1, 0);
    lv_obj_set_style_border_side(brand, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(brand, UI_COLOR_BORDER, 0);
    lv_obj_t *brand_text = lv_label_create(brand);
    lv_label_set_text(brand_text, "AQUA MONITOR");
    lv_obj_set_style_text_color(brand_text, UI_COLOR_ACCENT, 0);
    lv_obj_t *brand_line = lv_label_create(brand);
    lv_label_set_text(brand_line, "---- ><>");
    lv_obj_set_style_text_color(brand_line, UI_COLOR_BORDER, 0);

    lv_obj_t *tabview = lv_tabview_create(root, LV_DIR_BOTTOM, 36);
    lv_obj_set_width(tabview, LV_PCT(100));
    lv_obj_set_flex_grow(tabview, 1);
    lv_obj_set_style_bg_color(tabview, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(tabview, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(tabview, 0, 0);
    lv_obj_add_event_cb(tabview, tab_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *btns = lv_tabview_get_tab_btns(tabview);
    lv_obj_set_style_bg_color(btns, UI_COLOR_CARD, 0);
    lv_obj_set_style_bg_opa(btns, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(btns, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(btns, 1, 0);
    lv_obj_set_style_border_color(btns, UI_COLOR_BORDER, 0);
    lv_obj_set_style_text_color(btns, UI_COLOR_MUTED, LV_PART_ITEMS);
    lv_obj_set_style_text_color(btns, UI_COLOR_ACCENT, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(btns, lv_color_hex(0x0D2D48), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(btns, 4, LV_PART_ITEMS);

    lv_obj_t *content = lv_tabview_get_content(tabview);
    lv_obj_set_style_bg_color(content, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(content, LV_OPA_COVER, 0);

    lv_obj_t *tab_rt = lv_tabview_add_tab(tabview, "DATA");
    lv_obj_t *tab_manual = lv_tabview_add_tab(tabview, "CTRL");
    lv_obj_t *tab_cfg = lv_tabview_add_tab(tabview, "SET");
    lv_obj_t *tab_logs = lv_tabview_add_tab(tabview, "LOG");
    lv_obj_t *tab_sys = lv_tabview_add_tab(tabview, "SYS");

    build_realtime_tab(tab_rt);
    build_manual_tab(tab_manual);
    build_config_tab(tab_cfg);
    build_logs_tab(tab_logs);
    build_system_tab(tab_sys);
    build_config_modal(screen);
    build_trend_modal(screen);
    s_ui_ready = true;
}

static void refresh_ui(void)
{
    app_state_snapshot_t state;
    app_state_get_snapshot(&state);

    char temp_value[16];
    char do_value[16];
    char a0_value[16];
    char a1_value[16];
    char line[64];
    int64_t uptime_sec = state.uptime_ms / 1000;
    int64_t agent_age = state.agent_last_seen_ms > 0 ? (state.uptime_ms - state.agent_last_seen_ms) / 1000 : -1;

    trend_store_sample(&state);

    format_fixed(temp_value, sizeof(temp_value), state.temperature_c, 2);
    format_fixed(do_value, sizeof(do_value), state.dissolved_oxygen_mg_l, 2);
    format_fixed(a0_value, sizeof(a0_value), state.ads_a0_mv, 0);
    format_fixed(a1_value, sizeof(a1_value), state.ads_a1_mv, 0);

    snprintf(line, sizeof(line), "UP %llds", uptime_sec);
    lv_label_set_text(s_lbl_uptime, line);
    snprintf(line,
             sizeof(line),
             "W%s M%s A%s",
             state.wifi_connected ? "ON" : "OFF",
             state.mqtt_connected ? "ON" : "OFF",
             agent_age >= 0 ? "ON" : "OFF");
    lv_label_set_text(s_lbl_comm, line);

    snprintf(line, sizeof(line), "%s C\n%s", temp_value, state.temperature_valid ? "OK" : "ERR");
    lv_label_set_text(s_lbl_temp, line);
    snprintf(line, sizeof(line), "%s mg/L\nA0 %s mV", do_value, a0_value);
    lv_label_set_text(s_lbl_do, line);

    const char *water_str = "UNKNOWN";
    if (state.water_level == APP_WATER_LEVEL_NORMAL) {
        water_str = "NORMAL";
    } else if (state.water_level == APP_WATER_LEVEL_LOW) {
        water_str = "LOW";
    }
    snprintf(line, sizeof(line), "%s", water_str);
    lv_label_set_text(s_lbl_water, line);

    lv_label_set_text_fmt(s_lbl_devices,
                          "AIR %s\nWATER %s %s",
                          state.air_on ? "ON" : "OFF",
                          state.water_on ? "ON" : "OFF",
                          state.auto_mode ? "AUTO" : "MAN");

    const char *alarm = "NONE";
    if (state.water_level == APP_WATER_LEVEL_LOW) {
        alarm = "LOW LEVEL";
    } else if (state.low_oxygen_alarm) {
        alarm = "LOW DO";
    } else if (state.temp_low_alarm) {
        alarm = "LOW TEMP";
    } else if (state.temp_high_alarm) {
        alarm = "HIGH TEMP";
    }
    lv_label_set_text_fmt(s_lbl_alarm, "ALARM: %s", alarm);
    lv_obj_set_style_text_color(s_lbl_alarm, alarm[0] == 'N' ? UI_COLOR_GOOD : UI_COLOR_ACCENT, 0);

    set_switch_checked(s_sw_air, state.air_on);
    set_switch_checked(s_sw_water, state.water_on);
    set_switch_checked(s_sw_auto, state.auto_mode);
    if (state.water_level == APP_WATER_LEVEL_LOW) {
        lv_obj_add_state(s_sw_water, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(s_sw_water, LV_STATE_DISABLED);
    }

    trend_refresh_home_chart();
    if (ui_cont_trend_modal != NULL && !lv_obj_has_flag(ui_cont_trend_modal, LV_OBJ_FLAG_HIDDEN)) {
        trend_refresh_modal_chart();
    }

    app_event_log_entry_t logs[8];
    size_t log_count = app_event_log_get_recent(logs, 8);
    char log_text[768] = {0};
    for (size_t i = 0; i < log_count; i++) {
        char entry[160];
        snprintf(entry,
                 sizeof(entry),
                 "#%lu %s/%s %s\n",
                 (unsigned long)logs[i].id,
                 app_event_type_to_str(logs[i].type),
                 control_source_to_str(logs[i].source),
                 logs[i].message);
        strncat(log_text, entry, sizeof(log_text) - strlen(log_text) - 1);
    }
    lv_label_set_text(s_lbl_logs, log_count > 0 ? log_text : "No logs");
    config_update_cards();

    lv_label_set_text_fmt(s_lbl_system,
                          "UP %llds\nHEAP %lu  PSRAM %lu\nWiFi %s %s RSSI %d\nMQTT %s  Agent %s\nTouch %s  ADS %s  DS18B20 %s",
                          uptime_sec,
                          (unsigned long)state.free_heap,
                          (unsigned long)state.free_psram,
                          state.wifi_connected ? "ON" : "OFF",
                          state.ip_addr,
                          state.wifi_rssi,
                          state.mqtt_connected ? "ON" : "OFF",
                          agent_age >= 0 ? "ON" : "OFF",
                          state.touch_online ? "OK" : "ERR",
                          state.ads_ok ? "OK" : "ERR",
                          state.temperature_valid ? "OK" : "ERR");
}

static void ui_task(void *arg)
{
    (void)arg;
    create_boot_screen();
    int64_t last_refresh = 0;

    while (1) {
        int64_t now = esp_log_timestamp();
        if (s_ui_ready && now - last_refresh >= 1000) {
            last_refresh = now;
            refresh_ui();
        }
        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

esp_err_t ui_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    s_started = true;
    BaseType_t ok = xTaskCreate(ui_task, "ui_task", 8192, NULL, 4, NULL);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
