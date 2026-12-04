# ESP-IDF component. Host unit tests build the sources directly (see host_tests/).
if(ESP_PLATFORM)
    idf_component_register(SRCS "src/sms_cmd.c"
                           INCLUDE_DIRS "include")
endif()
