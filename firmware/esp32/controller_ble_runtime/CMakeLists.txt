# BLE-RUNTIME-20OCT app. Pinned to ESP-IDF v5.5.5 / esp32s3. Inert by default.
# Bench: idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bench.defaults"
cmake_minimum_required(VERSION 3.16)

set(BR_REQUIRED_TARGET "esp32s3")
set(BR_REQUIRED_IDF_VERSION "5.5.5")

# Only the two existing components this app needs (not the whole directory).
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../controller/components/controller_logic"
    "${CMAKE_CURRENT_LIST_DIR}/../controller/components/ctrl_ble_hid")

include("$ENV{IDF_PATH}/tools/cmake/project.cmake")
include("$ENV{IDF_PATH}/tools/cmake/version.cmake")
idf_build_set_property(MINIMAL_BUILD ON)

if(NOT IDF_TARGET STREQUAL BR_REQUIRED_TARGET)
    message(FATAL_ERROR "controller_ble_runtime: target '${IDF_TARGET}' unsupported; required ${BR_REQUIRED_TARGET}.")
endif()
if(DEFINED IDF_VERSION_MAJOR AND DEFINED IDF_VERSION_MINOR AND DEFINED IDF_VERSION_PATCH)
    set(br_idf "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}")
    if(NOT br_idf STREQUAL BR_REQUIRED_IDF_VERSION)
        message(FATAL_ERROR "controller_ble_runtime: ESP-IDF ${br_idf} unsupported; required v${BR_REQUIRED_IDF_VERSION}.")
    endif()
else()
    message(WARNING "controller_ble_runtime: IDF version variables absent; source guard applies.")
endif()

project(controller_ble_runtime)
