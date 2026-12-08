# T15-PREP-22OCT Raw Input logger. Installed MSVC + Windows SDK, x64 only.
#   cmake -S tools/controller_qualification/win_rawinput -B build/cq_rawinput -A x64
#   cmake --build build/cq_rawinput --config Release
cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(cq_rawinput C)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "cq_rawinput: Windows + MSVC required")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "cq_rawinput: x64 required (configure with -A x64)")
endif()
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(cq_rawinput cq_rawinput.c cq_fmt.c)
target_compile_definitions(cq_rawinput PRIVATE UNICODE _UNICODE)
target_compile_options(cq_rawinput PRIVATE /W4 /WX)
target_link_options(cq_rawinput PRIVATE /ENTRY:wmainCRTStartup)
target_link_libraries(cq_rawinput PRIVATE user32)
message(STATUS "cq_rawinput: compiler ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}, "
               "Windows SDK ${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION} (record in handoff)")
