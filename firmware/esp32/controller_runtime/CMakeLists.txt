cmake_minimum_required(VERSION 3.16)

# Minimal build: only main and its explicit requirements (no BT/Wi-Fi/NVS).
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(controller_runtime)

idf_build_get_property(controller_runtime_target IDF_TARGET)
if(NOT controller_runtime_target STREQUAL "esp32s3")
    message(FATAL_ERROR "controller_runtime targets esp32s3 only, got ${controller_runtime_target}")
endif()
