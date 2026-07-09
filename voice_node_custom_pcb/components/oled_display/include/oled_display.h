#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t oled_display_init(void);
void oled_display_boot_animation(void);
void oled_display_show_ready(void);
void oled_display_show_listening(void);
void oled_display_show_recognized(void);
void oled_display_show_command_sent(void);
void oled_display_show_water_on_ok(void);
void oled_display_show_water_off_ok(void);
void oled_display_show_air_on_ok(void);
void oled_display_show_air_off_ok(void);
void oled_display_show_protected(void);
void oled_display_show_failed(void);
void oled_display_show_monitor_on(void);
void oled_display_show_monitor_off(void);
void oled_display_show_ai_reply(void);

#ifdef __cplusplus
}
#endif
