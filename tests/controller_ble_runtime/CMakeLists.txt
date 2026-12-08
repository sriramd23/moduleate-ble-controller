# Native tests for BLE-RUNTIME-20OCT. Links the owned pure policy with the REAL
# existing sources in place (no fork): input pipeline + button/encoder cores,
# runtime snapshot/motion, axes/motion, report/owner and the SDK-free
# ctrl_ble_core (readiness + owner bridge). No SDK shim is used.
cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(controller_ble_runtime_native C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(app_dir "${repo_root}/firmware/esp32/controller_ble_runtime")
set(runtime_dir "${repo_root}/firmware/esp32/controller_runtime/main")
set(joy_dir "${repo_root}/firmware/esp32/joystick_acquisition/main")
set(input_dir "${repo_root}/firmware/esp32/input_integration/main")
set(logic_dir "${repo_root}/firmware/common/controller_logic")
set(ble_dir "${repo_root}/firmware/esp32/controller/components/ctrl_ble_hid")

add_executable(test_controller_ble_runtime
    test_controller_ble_runtime.c
    "${app_dir}/main/br_policy.c"
    "${runtime_dir}/runtime_motion.c"
    "${runtime_dir}/runtime_snapshot.c"
    "${input_dir}/input_pipeline.c"
    "${logic_dir}/controller_axes.c"
    "${logic_dir}/controller_motion.c"
    "${logic_dir}/controller_button.c"
    "${logic_dir}/controller_encoder.c"
    "${logic_dir}/controller_report.c"
    "${logic_dir}/controller_owner.c"
    "${ble_dir}/ctrl_ble_core.c")
target_include_directories(test_controller_ble_runtime PRIVATE
    "${app_dir}/main" "${runtime_dir}" "${joy_dir}" "${input_dir}" "${logic_dir}"
    "${ble_dir}/include" "${repo_root}/driver/include")
target_compile_definitions(test_controller_ble_runtime PRIVATE BR_APP_DIR="${app_dir}")

if(MSVC)
    set(warn /W4)
    set(owned_werror /WX)
else()
    set(warn -Wall -Wextra -Wpedantic)
    set(owned_werror -Werror)
endif()
target_compile_options(test_controller_ble_runtime PRIVATE ${warn})
# Warnings-as-errors only for files owned by this task.
set_source_files_properties(test_controller_ble_runtime.c "${app_dir}/main/br_policy.c"
    PROPERTIES COMPILE_OPTIONS "${owned_werror}")

enable_testing()
add_test(NAME controller_ble_runtime COMMAND test_controller_ble_runtime)
