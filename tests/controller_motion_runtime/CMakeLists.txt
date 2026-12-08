# Native (host) tests for MOTION-PREVIEW-20OCT. Builds the owned pure preview
# wrapper together with the REAL existing snapshot policy, controller_axes and
# controller_motion cores, and the input pipeline with its button/encoder cores
# (boot-held ENABLE case), all linked in place (no fork). No SDK shim: none of
# these sources includes an ESP-IDF header. joystick_acquisition.c and
# ads1115.c are not needed: runtime_snapshot.c uses only their header types.
cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(controller_motion_runtime_native C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(runtime_dir "${repo_root}/firmware/esp32/controller_runtime/main")
set(joy_dir "${repo_root}/firmware/esp32/joystick_acquisition/main")
set(input_dir "${repo_root}/firmware/esp32/input_integration/main")
set(logic_dir "${repo_root}/firmware/common/controller_logic")

add_executable(test_controller_motion_runtime
    test_controller_motion_runtime.c
    "${runtime_dir}/runtime_motion.c"
    "${runtime_dir}/runtime_snapshot.c"
    "${logic_dir}/controller_axes.c"
    "${logic_dir}/controller_motion.c"
    "${input_dir}/input_pipeline.c"
    "${logic_dir}/controller_button.c"
    "${logic_dir}/controller_encoder.c")
target_include_directories(test_controller_motion_runtime PRIVATE
    "${runtime_dir}" "${joy_dir}" "${input_dir}" "${logic_dir}"
    "${repo_root}/driver/include")

# Warnings-as-errors only for files owned by this task; shared sources are
# compiled with warnings visible but are read-only here.
if(MSVC)
    set(warn /W4)
    set(owned_werror /WX)
else()
    set(warn -Wall -Wextra -Wpedantic)
    set(owned_werror -Werror)
endif()
target_compile_options(test_controller_motion_runtime PRIVATE ${warn})
set_source_files_properties(
    test_controller_motion_runtime.c
    "${runtime_dir}/runtime_motion.c"
    PROPERTIES COMPILE_OPTIONS "${owned_werror}")

enable_testing()
add_test(NAME controller_motion_runtime COMMAND test_controller_motion_runtime)
