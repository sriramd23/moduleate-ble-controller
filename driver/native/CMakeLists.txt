# Native build for the portable ADS1115 core and its software tests.
#
# Task T01 selected this build route; task T02 owns the sources.  This builds
# for the HOST, not for any microcontroller.  A green build here is a software
# result and establishes nothing about real silicon (evidence origin:
# native_test).
#
# Toolchain actually used and recorded: see docs/toolchain.md.
# Build and run with scripts/native-build.bat (Windows), which sets up the
# MSVC environment first.

cmake_minimum_required(VERSION 3.20)
project(moduleate_ads1115_native C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

# Warning-clean is an exit criterion for T02, so warnings are errors.
if(MSVC)
  add_compile_options(/W4 /WX /permissive-)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Werror
                      -Wconversion -Wsign-conversion -Wshadow)
endif()

# The portable core. No SDK includes, no allocation, no platform headers.
add_library(ads1115_core STATIC
  ${CMAKE_CURRENT_SOURCE_DIR}/../core/ads1115.c
)
target_include_directories(ads1115_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

add_executable(ads1115_tests
  tests/test_main.c
  tests/mock_bus.c
  tests/test_encoding.c
  tests/test_wire.c
  tests/test_bounded.c
  tests/test_args.c
)
target_link_libraries(ads1115_tests PRIVATE ads1115_core)
target_include_directories(ads1115_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/tests
)

enable_testing()
add_test(NAME ads1115_native_tests COMMAND ads1115_tests)
set_tests_properties(ads1115_native_tests PROPERTIES TIMEOUT 10)
