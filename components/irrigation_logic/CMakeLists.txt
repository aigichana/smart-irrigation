# ESP-IDF component. Host unit tests build the sources directly (see host_tests/).
if(ESP_PLATFORM)
    idf_component_register(SRCS "src/irrigation.c" "src/irr_commands.c"
                           INCLUDE_DIRS "include"
                           REQUIRES sms_cmd)
endif()
