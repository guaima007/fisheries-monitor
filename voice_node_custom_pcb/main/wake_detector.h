#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t wake_detector_init(void);
bool wake_detector_ready(void);
bool wake_detector_feed(const int16_t *pcm, size_t samples);
bool wake_detector_is_awake(void);
int64_t wake_detector_awake_until_ms(void);

