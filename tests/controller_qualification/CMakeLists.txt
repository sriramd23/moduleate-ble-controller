# Native tests for T15-PREP-22OCT pure parts (br_qual + cq_fmt) and the
# Python offline analyzer tests (stdlib unittest; skipped if no Python 3).
cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(controller_qualification_native C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(app_dir "${repo_root}/firmware/esp32/controller_ble_runtime/main")
set(cq_dir "${repo_root}/tools/controller_qualification/win_rawinput")

add_executable(test_controller_qualification
    test_controller_qualification.c "${app_dir}/br_qual.c" "${cq_dir}/cq_fmt.c")
# br_qual.h includes br_policy.h (headers only; no policy code linked).
target_include_directories(test_controller_qualification PRIVATE
    "${app_dir}" "${cq_dir}"
    "${repo_root}/firmware/esp32/controller_runtime/main"
    "${repo_root}/firmware/esp32/joystick_acquisition/main"
    "${repo_root}/firmware/esp32/input_integration/main"
    "${repo_root}/firmware/common/controller_logic"
    "${repo_root}/firmware/esp32/controller/components/ctrl_ble_hid/include"
    "${repo_root}/driver/include")
if(MSVC)
    target_compile_options(test_controller_qualification PRIVATE /W4 /WX)
else()
    target_compile_options(test_controller_qualification PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

enable_testing()
add_executable(test_br_qtx test_br_qtx.c "${app_dir}/br_qtx.c")
target_include_directories(test_br_qtx PRIVATE "${app_dir}")
if(MSVC)
    target_compile_options(test_br_qtx PRIVATE /W4 /WX)
else()
    target_compile_options(test_br_qtx PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME controller_checked_transport COMMAND test_br_qtx)
add_test(NAME controller_qualification_native COMMAND test_controller_qualification)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME controller_qualification_python
             COMMAND "${Python3_EXECUTABLE}" -I -m unittest discover -s "${CMAKE_CURRENT_LIST_DIR}" -p "test_*.py" -v)
endif()
