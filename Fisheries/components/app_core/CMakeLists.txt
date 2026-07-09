idf_component_register(SRCS "src/app_core.c"
                    INCLUDE_DIRS "include"
                    REQUIRES relay_board esp_driver_gpio esp_timer nvs_flash esp_netif esp_system)
