idf_component_register(SRCS "src/oled_display.c"
                    INCLUDE_DIRS "include"
                    REQUIRES esp_driver_i2c esp_timer freertos log)
