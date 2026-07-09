idf_component_register(SRCS "src/display_port.c"
                    INCLUDE_DIRS "include"
                    REQUIRES app_core esp_lcd esp_driver_gpio esp_driver_spi esp_driver_i2c esp_timer lvgl)
