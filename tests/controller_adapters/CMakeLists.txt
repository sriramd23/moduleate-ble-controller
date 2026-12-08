# Native synthetic adapter tests against FAKE SDK shims (shim/ first on the
# include path). Portable sources are referenced, not copied.
cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(controller_adapters_native C)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
set(COMMON "${ROOT}/firmware/common/controller_logic")
set(COMP "${ROOT}/firmware/esp32/controller/components")

add_executable(test_controller_adapters
    test_adapters.c
    shim/fake_sdk.c
    ${COMP}/ctrl_gpio_input/ctrl_gpio_input.c
    ${COMP}/ctrl_nvs_settings/ctrl_nvs_settings.c
    ${COMP}/ctrl_ble_hid/ctrl_ble_core.c
    ${COMMON}/controller_axes.c ${COMMON}/controller_motion.c ${COMMON}/controller_button.c
    ${COMMON}/controller_encoder.c ${COMMON}/controller_settings.c
    ${COMMON}/controller_report.c ${COMMON}/controller_owner.c)
target_include_directories(test_controller_adapters PRIVATE
    shim ${COMP}/ctrl_gpio_input/include ${COMP}/ctrl_nvs_settings/include
    ${COMP}/ctrl_ble_hid/include ${COMMON})
if(MSVC)
    target_compile_options(test_controller_adapters PRIVATE /W4 /WX /permissive-)
else()
    target_compile_options(test_controller_adapters PRIVATE -Wall -Wextra -Werror)
endif()

enable_testing()
add_test(NAME controller_adapters COMMAND test_controller_adapters)

# Actual ctrl_ble_hid.c against FAKE FreeRTOS/NimBLE shims (shim_ble/ first,
# including a single-thread <stdatomic.h> stand-in). Epoch limit lowered so
# the saturation boundary is reachable; production default is UINT_MAX.
foreach(t test_ble_hid test_ble_hid_faulted)
    add_executable(${t} ${t}.c shim_ble/fake_ble.c
        ${COMP}/ctrl_ble_hid/ctrl_ble_hid.c ${COMP}/ctrl_ble_hid/ctrl_ble_core.c
        ${COMMON}/controller_axes.c ${COMMON}/controller_motion.c ${COMMON}/controller_button.c
        ${COMMON}/controller_encoder.c ${COMMON}/controller_settings.c
        ${COMMON}/controller_report.c ${COMMON}/controller_owner.c)
    target_include_directories(${t} PRIVATE shim_ble shim ${COMP}/ctrl_ble_hid/include ${COMMON})
    target_compile_definitions(${t} PRIVATE CTRL_BLE_EPOCH_LIMIT=200u)
    if(MSVC)
        target_compile_options(${t} PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(${t} PRIVATE -Wall -Wextra -Werror)
    endif()
    add_test(NAME ${t} COMMAND ${t})
endforeach()
