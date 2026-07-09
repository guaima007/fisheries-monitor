idf_component_register(SRCS "src/voice_ws.c"
                    INCLUDE_DIRS "include"
                    REQUIRES esp_websocket_client esp_event log)
