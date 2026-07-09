idf_component_register(SRCS "src/voice_player.c"
                    INCLUDE_DIRS "include"
                    REQUIRES driver esp_driver_i2s fatfs sdmmc)
