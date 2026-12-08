cmake_minimum_required(VERSION 3.16)

# Minimal build: only main and its explicit requirements (no BT/Wi-Fi/NVS).
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(input_integration)

idf_build_get_property(input_integration_target IDF_TARGET)
if(NOT input_integration_target STREQUAL "esp32s3")
    message(FATAL_ERROR "input_integration targets esp32s3 only, got ${input_integration_target}")
endif()
