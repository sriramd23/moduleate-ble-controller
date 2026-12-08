# Shared sources linked in place by relative path (never copied). Pure cores
# (axes/motion/button/encoder/report/owner) come from the existing
# controller_logic component; the BLE adapter and owner bridge from ctrl_ble_hid.
set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../../../..")
set(runtime_dir "${repo_root}/firmware/esp32/controller_runtime/main")
set(joy_dir "${repo_root}/firmware/esp32/joystick_acquisition/main")
set(input_dir "${repo_root}/firmware/esp32/input_integration/main")
set(gpio_dir "${repo_root}/firmware/esp32/controller/components/ctrl_gpio_input")

idf_component_register(
    SRCS "ble_runtime_main.c"
         "br_policy.c"
         "br_qual.c"
         "br_qtx.c"
         "br_settings.c"
         "br_settings_nvs.c"
         "${runtime_dir}/runtime_snapshot.c"
         "${runtime_dir}/runtime_motion.c"
         "${joy_dir}/joystick_i2c_adapter.c"
         "${joy_dir}/joystick_acquisition.c"
         "${repo_root}/driver/core/ads1115.c"
         "${gpio_dir}/ctrl_gpio_input.c"
         "${input_dir}/input_pipeline.c"
    INCLUDE_DIRS "." "${runtime_dir}" "${repo_root}/driver/include" "${joy_dir}"
                 "${input_dir}" "${gpio_dir}/include"
    REQUIRES controller_logic ctrl_ble_hid bt nvs_flash esp_driver_i2c esp_driver_gpio
             esp_timer freertos esp_common log
             # usb_serial_jtag driver/VFS: called only when QUAL_TRACE is on.
             esp_driver_usb_serial_jtag)
# Owned sources: warnings are errors.
set_source_files_properties("ble_runtime_main.c" "br_policy.c" "br_qual.c" "br_qtx.c" "br_settings.c" "br_settings_nvs.c"
    PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
