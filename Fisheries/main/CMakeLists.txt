idf_component_register(SRCS "main.c"
                    INCLUDE_DIRS "."
                    REQUIRES ads1115_driver ds18b20_sensor app_core display_port ui agent_bridge mqtt_bridge voice_player nvs_flash esp_driver_gpio esp_driver_i2c)
