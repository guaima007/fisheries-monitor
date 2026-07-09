idf_component_register(SRCS "src/agent_bridge.c"
                    INCLUDE_DIRS "include"
                    REQUIRES app_core esp_http_server esp_wifi esp_netif esp_event nvs_flash cjson)
