#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DISPLAY_PORT_H_RES 320
#define DISPLAY_PORT_V_RES 240

esp_err_t display_port_init(void);
void display_port_set_backlight(bool on);

#ifdef __cplusplus
}
#endif
