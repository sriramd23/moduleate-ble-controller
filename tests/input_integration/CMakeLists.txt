# Native (host) tests for INPUT-INTEGRATION-17OCT glue policy. Standalone:
# no ESP-IDF, no SDK shims needed (input_pipeline is pure C17). Builds the
# application's input_pipeline.c against the REAL shared cores in place.
cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(input_integration_native C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(controller_logic "${repo_root}/firmware/common/controller_logic")
set(app_main_dir "${repo_root}/firmware/esp32/input_integration/main")

add_executable(test_input_pipeline
    test_input_pipeline.c
    "${app_main_dir}/input_pipeline.c"
    "${controller_logic}/controller_button.c"
    "${controller_logic}/controller_encoder.c")
target_include_directories(test_input_pipeline PRIVATE "${app_main_dir}" "${controller_logic}")

# Warnings-as-errors only for files owned by this task; shared cores are
# compiled with warnings visible but cannot be edited here.
if(MSVC)
    target_compile_options(test_input_pipeline PRIVATE /W4)
    set(owned_werror /WX)
else()
    target_compile_options(test_input_pipeline PRIVATE -Wall -Wextra -Wpedantic)
    set(owned_werror -Werror)
endif()
set_source_files_properties(test_input_pipeline.c "${app_main_dir}/input_pipeline.c"
    PROPERTIES COMPILE_OPTIONS "${owned_werror}")

enable_testing()
add_test(NAME input_pipeline COMMAND test_input_pipeline)
