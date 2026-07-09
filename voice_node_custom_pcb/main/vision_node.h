#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t vision_node_start(void);
esp_err_t vision_node_stop(void);
bool vision_node_is_running(void);

#ifdef __cplusplus
}
#endif
