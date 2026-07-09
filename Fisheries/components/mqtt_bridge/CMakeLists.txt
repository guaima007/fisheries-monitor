idf_component_register(SRCS "src/mqtt_bridge.c"
                    INCLUDE_DIRS "include"
                    REQUIRES app_core mqtt cjson esp-tls voice_player esp_timer)
