# Controller adapter build harness. Pinned to ESP-IDF v5.5.5 / esp32s3,
# same guards as firmware/esp32/usb_probe. The app is inert (main/main.c).
cmake_minimum_required(VERSION 3.16)

set(CTRL_REQUIRED_TARGET "esp32s3")
set(CTRL_REQUIRED_IDF_VERSION "5.5.5")

include("$ENV{IDF_PATH}/tools/cmake/project.cmake")
include("$ENV{IDF_PATH}/tools/cmake/version.cmake")
idf_build_set_property(MINIMAL_BUILD ON)

set(ctrl_target "${IDF_TARGET}")
if(NOT ctrl_target STREQUAL CTRL_REQUIRED_TARGET)
    message(FATAL_ERROR "controller: target '${ctrl_target}' unsupported; required ${CTRL_REQUIRED_TARGET}.")
endif()
if(DEFINED IDF_VERSION_MAJOR AND DEFINED IDF_VERSION_MINOR AND DEFINED IDF_VERSION_PATCH)
    set(ctrl_idf "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}")
    if(NOT ctrl_idf STREQUAL CTRL_REQUIRED_IDF_VERSION)
        message(FATAL_ERROR "controller: ESP-IDF ${ctrl_idf} unsupported; required v${CTRL_REQUIRED_IDF_VERSION}.")
    endif()
else()
    message(WARNING "controller: IDF version variables absent; main.c compile guard applies.")
endif()

project(esp32_controller_adapters)
