idf_component_register(SRCS "src/ds18b20_sensor.c"
                    INCLUDE_DIRS "include"
                    REQUIRES ds18b20 onewire_bus esp_driver_gpio)
