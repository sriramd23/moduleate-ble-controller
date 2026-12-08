# Shared sources are linked in place by relative path (never copied):
# ADS1115 core, joystick adapter/engine, GPIO adapter, input pipeline and the
# button/encoder cores.
set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../../../..")
set(joy_dir "${repo_root}/firmware/esp32/joystick_acquisition/main")
set(input_dir "${repo_root}/firmware/esp32/input_integration/main")
set(gpio_dir "${repo_root}/firmware/esp32/controller/components/ctrl_gpio_input")
set(logic_dir "${repo_root}/firmware/common/controller_logic")

idf_component_register(
    SRCS "controller_runtime_main.c"
         "runtime_snapshot.c"
         "runtime_motion.c"
         "${logic_dir}/controller_axes.c"
         "${logic_dir}/controller_motion.c"
         "${joy_dir}/joystick_i2c_adapter.c"
         "${joy_dir}/joystick_acquisition.c"
         "${repo_root}/driver/core/ads1115.c"
         "${gpio_dir}/ctrl_gpio_input.c"
         "${input_dir}/input_pipeline.c"
         "${logic_dir}/controller_button.c"
         "${logic_dir}/controller_encoder.c"
    INCLUDE_DIRS "." "${repo_root}/driver/include" "${joy_dir}" "${input_dir}"
                 "${gpio_dir}/include" "${logic_dir}"
    REQUIRES esp_driver_i2c esp_driver_gpio esp_timer freertos esp_common log)
