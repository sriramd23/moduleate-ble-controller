# Native tests for SETTINGS-22OCT. Links the owned pure br_settings.c with the
# REAL existing sources in place (no fork): settings codec, axes/motion/button/
# encoder cores, runtime motion/snapshot and input pipeline. The NVS SDK is
# replaced by an in-test fault stub of br_store_ops_t (not the ESP-IDF binding).
cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(controller_settings_runtime_native C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(app_dir "${repo_root}/firmware/esp32/controller_ble_runtime")
set(runtime_dir "${repo_root}/firmware/esp32/controller_runtime/main")
set(input_dir "${repo_root}/firmware/esp32/input_integration/main")
set(logic_dir "${repo_root}/firmware/common/controller_logic")

add_executable(test_controller_settings_runtime
    test_controller_settings_runtime.c
    "${app_dir}/main/br_settings.c"
    "${runtime_dir}/runtime_motion.c"
    "${runtime_dir}/runtime_snapshot.c"
    "${input_dir}/input_pipeline.c"
    "${logic_dir}/controller_settings.c"
    "${logic_dir}/controller_axes.c"
    "${logic_dir}/controller_motion.c"
    "${logic_dir}/controller_button.c"
    "${logic_dir}/controller_encoder.c")
target_include_directories(test_controller_settings_runtime PRIVATE
    "${app_dir}/main" "${runtime_dir}" "${input_dir}" "${logic_dir}"
    "${repo_root}/firmware/esp32/joystick_acquisition/main" "${repo_root}/driver/include")
target_compile_definitions(test_controller_settings_runtime PRIVATE BR_APP_DIR="${app_dir}")

if(MSVC)
    set(warn /W4)
    set(owned_werror /WX)
else()
    set(warn -Wall -Wextra -Wpedantic)
    set(owned_werror -Werror)
endif()
target_compile_options(test_controller_settings_runtime PRIVATE ${warn})
set_source_files_properties(test_controller_settings_runtime.c "${app_dir}/main/br_settings.c"
    PROPERTIES COMPILE_OPTIONS "${owned_werror}")

enable_testing()
add_test(NAME controller_settings_runtime COMMAND test_controller_settings_runtime)
