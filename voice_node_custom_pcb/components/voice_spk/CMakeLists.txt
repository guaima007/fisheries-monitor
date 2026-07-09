idf_component_register(SRCS "src/voice_spk.c"
                    INCLUDE_DIRS "include"
                    REQUIRES driver esp_driver_i2s log esp_timer)
