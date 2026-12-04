# ESP-IDF component (requires ESP-IDF v5.3+ for the split esp_driver_* components).
# Host unit tests build src/ directly (see host_tests/); port/ is ESP32-only.
if(ESP_PLATFORM)
    idf_component_register(SRCS "src/at_parser.c"
                                "src/gsm_modem.c"
                                "port/esp32/gsm_port_esp32.c"
                           INCLUDE_DIRS "include" "port/esp32"
                           REQUIRES esp_driver_uart
                           PRIV_REQUIRES esp_driver_gpio esp_timer)
endif()
