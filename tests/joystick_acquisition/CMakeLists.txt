# Native (host) tests for JOYSTICK-ACQUISITION-17OCT. Builds the production
# engine/adapter sources and the REAL shared ADS1115 core in place (no fork).
# The adapter test uses minimal ESP-IDF v5.5.5 shims from sdk_shim/.
cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(joystick_acquisition_native C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(driver_dir "${repo_root}/driver")
set(app_main_dir "${repo_root}/firmware/esp32/joystick_acquisition/main")

add_executable(test_joystick_acquisition
    test_joystick_acquisition.c
    "${repo_root}/firmware/common/controller_logic/controller_axes.c"
    "${app_main_dir}/joystick_acquisition.c"
    "${driver_dir}/core/ads1115.c")
target_include_directories(test_joystick_acquisition PRIVATE
    "${app_main_dir}" "${driver_dir}/include"
    "${repo_root}/firmware/common/controller_logic")

add_executable(test_joystick_i2c_adapter
    test_joystick_i2c_adapter.c
    "${app_main_dir}/joystick_i2c_adapter.c"
    "${driver_dir}/core/ads1115.c")
target_include_directories(test_joystick_i2c_adapter PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/sdk_shim" "${app_main_dir}" "${driver_dir}/include")

# Warnings-as-errors only for files owned by this task; the shared core is
# compiled with warnings visible but cannot be edited here.
if(MSVC)
    set(warn /W4)
    set(owned_werror /WX)
else()
    set(warn -Wall -Wextra -Wpedantic)
    set(owned_werror -Werror)
endif()
target_compile_options(test_joystick_acquisition PRIVATE ${warn})
target_compile_options(test_joystick_i2c_adapter PRIVATE ${warn})
set_source_files_properties(
    test_joystick_acquisition.c
    test_joystick_i2c_adapter.c
    "${app_main_dir}/joystick_acquisition.c"
    "${app_main_dir}/joystick_i2c_adapter.c"
    PROPERTIES COMPILE_OPTIONS "${owned_werror}")

enable_testing()
add_test(NAME joystick_acquisition COMMAND test_joystick_acquisition)
add_test(NAME joystick_i2c_adapter COMMAND test_joystick_i2c_adapter)
