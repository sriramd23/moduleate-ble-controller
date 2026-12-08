idf_component_register(SRCS "ctrl_gpio_input.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio)
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,-u,ctrl_gpio_input_configure" "-Wl,-u,ctrl_gpio_input_read"
    "-Wl,-u,ctrl_gpio_input_deconfigure")
