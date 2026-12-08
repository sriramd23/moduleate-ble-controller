cmake_minimum_required(VERSION 3.16)

# Minimal build: only main and its explicit requirements (no BT/Wi-Fi/NVS).
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(joystick_acquisition)

idf_build_get_property(joystick_acquisition_target IDF_TARGET)
if(NOT joystick_acquisition_target STREQUAL "esp32s3")
    message(FATAL_ERROR "joystick_acquisition targets esp32s3 only, got ${joystick_acquisition_target}")
endif()
