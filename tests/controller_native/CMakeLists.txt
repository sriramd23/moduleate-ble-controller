# Native build for the T13A controller axis core and its synthetic tests.
#
# Builds for the HOST only. A pass is a software result (evidence origin:
# native_test); it is not physical calibration, HID or controller evidence.
# Build and run with scripts/controller-native-build.bat (Windows).

cmake_minimum_required(VERSION 3.25)
# Root build adaptation: keep Debug checks, embed debug information (/Z7)
# instead of using the compiler PDB service that failed with C1902 locally.
# CMake CMP0141 must be NEW before project()/compiler detection.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(controller_native C)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()
if(MSVC)
  add_compile_options(/W4 /WX /permissive-)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion -Wshadow)
endif()
add_executable(controller_axes_tests test_axes.c
  ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/common/controller_logic/controller_axes.c)
target_include_directories(controller_axes_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/common/controller_logic)
enable_testing()
add_test(NAME controller_axes_native COMMAND controller_axes_tests)
set_tests_properties(controller_axes_native PROPERTIES TIMEOUT 10)

# T13B motion core: separate executable; same native_test evidence origin.
add_executable(controller_motion_tests test_motion.c
  ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/common/controller_logic/controller_motion.c)
target_include_directories(controller_motion_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/common/controller_logic)
add_test(NAME controller_motion_native COMMAND controller_motion_tests)
set_tests_properties(controller_motion_native PROPERTIES TIMEOUT 10)

# T13C button debounce primitive: separate executable; same native_test origin.
add_executable(controller_button_tests test_button.c
  ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/common/controller_logic/controller_button.c)
target_include_directories(controller_button_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/common/controller_logic)
add_test(NAME controller_button_native COMMAND controller_button_tests)
set_tests_properties(controller_button_native PROPERTIES TIMEOUT 10)

# Offline batch 2026-10-13 (dispatch-controller-offline): separate suites,
# same native_test origin. Synthetic fixtures only; no hardware/BLE evidence.
set(CONTROLLER_LOGIC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/common/controller_logic)
function(controller_offline_test name)
  add_executable(${name}_tests test_${name}.c ${ARGN})
  target_include_directories(${name}_tests PRIVATE ${CONTROLLER_LOGIC_DIR})
  add_test(NAME controller_${name}_native COMMAND ${name}_tests)
  set_tests_properties(controller_${name}_native PROPERTIES TIMEOUT 10)
endfunction()
controller_offline_test(encoder ${CONTROLLER_LOGIC_DIR}/controller_encoder.c)
controller_offline_test(settings ${CONTROLLER_LOGIC_DIR}/controller_settings.c
  ${CONTROLLER_LOGIC_DIR}/controller_axes.c ${CONTROLLER_LOGIC_DIR}/controller_motion.c
  ${CONTROLLER_LOGIC_DIR}/controller_button.c ${CONTROLLER_LOGIC_DIR}/controller_encoder.c)
controller_offline_test(report ${CONTROLLER_LOGIC_DIR}/controller_report.c)
controller_offline_test(owner ${CONTROLLER_LOGIC_DIR}/controller_owner.c
  ${CONTROLLER_LOGIC_DIR}/controller_report.c)
controller_offline_test(pipeline ${CONTROLLER_LOGIC_DIR}/controller_axes.c
  ${CONTROLLER_LOGIC_DIR}/controller_motion.c ${CONTROLLER_LOGIC_DIR}/controller_button.c
  ${CONTROLLER_LOGIC_DIR}/controller_encoder.c ${CONTROLLER_LOGIC_DIR}/controller_owner.c
  ${CONTROLLER_LOGIC_DIR}/controller_report.c)
