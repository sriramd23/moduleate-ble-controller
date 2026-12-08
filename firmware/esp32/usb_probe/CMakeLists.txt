# T01-ESP-PROBE: minimal ESP32-S3 startup / USB serial/JTAG console probe.
# Pinned to ESP-IDF v5.5.5 and target esp32s3. Configuration fails for any
# other target or SDK version instead of building a probe of unknown pedigree.

cmake_minimum_required(VERSION 3.16)

set(PROBE_REQUIRED_TARGET "esp32s3")
set(PROBE_REQUIRED_IDF_VERSION "5.5.5")

include("$ENV{IDF_PATH}/tools/cmake/project.cmake")
include("$ENV{IDF_PATH}/tools/cmake/version.cmake")
# Only main and its SDK dependencies are needed for this diagnostic.
idf_build_set_property(MINIMAL_BUILD ON)

# Target guard (configure time). Fail closed: an undeterminable target is
# treated as a configuration error, not as permission to continue.
# project.cmake initializes the cache variable before project(); the build
# property is populated later, inside idf_build_process().
set(probe_target "${IDF_TARGET}")
if(NOT probe_target)
    message(FATAL_ERROR
        "usb_probe: could not read IDF_TARGET; "
        "refusing to configure. Required target: ${PROBE_REQUIRED_TARGET}.")
endif()
if(NOT probe_target STREQUAL PROBE_REQUIRED_TARGET)
    message(FATAL_ERROR
        "usb_probe: target '${probe_target}' is not supported. "
        "Required target: ${PROBE_REQUIRED_TARGET} (run: idf.py set-target esp32s3).")
endif()

# SDK version guard (configure time). If the IDF_VERSION_* variables are not
# available, main/main.c repeats the check with esp_idf_version.h macros, so a
# mismatched SDK still fails before an image is produced.
if(DEFINED IDF_VERSION_MAJOR AND DEFINED IDF_VERSION_MINOR AND DEFINED IDF_VERSION_PATCH)
    set(probe_idf_version "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}")
    if(NOT probe_idf_version STREQUAL PROBE_REQUIRED_IDF_VERSION)
        message(FATAL_ERROR
            "usb_probe: ESP-IDF ${probe_idf_version} is not supported. "
            "Required: v${PROBE_REQUIRED_IDF_VERSION}.")
    endif()
else()
    message(WARNING
        "usb_probe: IDF_VERSION_MAJOR/MINOR/PATCH not defined at configure time; "
        "version is enforced only by the compile-time guard in main/main.c.")
endif()

project(esp32_usb_probe)
