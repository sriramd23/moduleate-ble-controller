# Links the EXISTING shared cores and GPIO adapter in place (not copied).
set(controller_logic "${CMAKE_CURRENT_LIST_DIR}/../../../common/controller_logic")
set(gpio_adapter "${CMAKE_CURRENT_LIST_DIR}/../../controller/components/ctrl_gpio_input")

idf_component_register(
    SRCS "input_integration_main.c"
         "input_pipeline.c"
         "${controller_logic}/controller_button.c"
         "${controller_logic}/controller_encoder.c"
         "${gpio_adapter}/ctrl_gpio_input.c"
    INCLUDE_DIRS "." "${controller_logic}" "${gpio_adapter}/include"
    REQUIRES log freertos esp_common esp_timer esp_driver_gpio)
