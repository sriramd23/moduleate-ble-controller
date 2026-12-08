idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       REQUIRES ctrl_gpio_input ctrl_nvs_settings ctrl_ble_hid controller_logic)
