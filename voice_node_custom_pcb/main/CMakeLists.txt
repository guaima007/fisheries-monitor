idf_component_register(SRCS "main.c"
                         "vision_node.c"
                         "vision_model.cpp"
                         "video_stream.c"
                         "wake_detector.c"
                    INCLUDE_DIRS "."
                    REQUIRES voice_mic
                             voice_spk
                             voice_ws
                             oled_display
                             esp_websocket_client
                             esp32-camera
                             cjson
                             mqtt
                             esp-tls
                             esp_driver_ledc
                             esp_driver_gpio
                             nvs_flash
                             esp_wifi
                             esp_event
                             esp_netif
                             esp_timer
                             esp-sr
                             fish_detect
                             log)
