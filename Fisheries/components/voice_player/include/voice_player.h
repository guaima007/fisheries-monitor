#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOICE_PROMPT_AIR_ON_OK = 0,
    VOICE_PROMPT_AIR_OFF_OK,
    VOICE_PROMPT_WATER_ON_OK,
    VOICE_PROMPT_WATER_OFF_OK,
    VOICE_PROMPT_WATER_LOW_REJECT,
    VOICE_PROMPT_LOW_OXYGEN_ALARM,
    VOICE_PROMPT_NO_ALARM,
    VOICE_PROMPT_HAS_ALARM,
    VOICE_PROMPT_SENSOR_INVALID,
    VOICE_PROMPT_AI_DONE,
} voice_prompt_t;

esp_err_t voice_player_init(void);
esp_err_t voice_player_play(voice_prompt_t prompt);
esp_err_t voice_player_play_id(const char *voice_id);

#ifdef __cplusplus
}
#endif
