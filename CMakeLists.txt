cmake_minimum_required(VERSION 3.20)
project(OpenTaskMan LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(OPENTASKMAN_MACOS_STATIC_PREFIX "" CACHE PATH "Prefix with static macOS dependency archives")
find_package(Threads REQUIRED)

if(OPENTASKMAN_MACOS_STATIC_PREFIX)
    if(NOT APPLE)
        message(FATAL_ERROR "OPENTASKMAN_MACOS_STATIC_PREFIX requires macOS")
    endif()
    set(static_prefix "${OPENTASKMAN_MACOS_STATIC_PREFIX}")
    find_package(SDL3 3.2 CONFIG REQUIRED COMPONENTS SDL3-static
        PATHS "${static_prefix}" NO_DEFAULT_PATH)
    set(sdl_target SDL3::SDL3-static)

    set(cairo_archives)
    foreach(library cairo pixman-1 png16 z)
        set(archive "${static_prefix}/lib/lib${library}.a")
        if(NOT EXISTS "${archive}")
            message(FATAL_ERROR "Missing static archive: ${archive}")
        endif()
        list(APPEND cairo_archives "${archive}")
    endforeach()
    find_library(cairo_application_services ApplicationServices REQUIRED)
    find_library(cairo_core_text CoreText REQUIRED)
    add_library(cairo_macos_static INTERFACE)
    target_include_directories(cairo_macos_static INTERFACE "${static_prefix}/include/cairo")
    target_link_libraries(cairo_macos_static INTERFACE
        ${cairo_archives} "${cairo_application_services}" "${cairo_core_text}")
    set(cairo_target cairo_macos_static)
else()
    set(sdl_target SDL3::SDL3)
    find_package(SDL3 3.2 CONFIG REQUIRED)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND AND NOT CMAKE_CROSSCOMPILING)
        pkg_check_modules(CAIRO QUIET IMPORTED_TARGET cairo>=1.18.0)
    endif()
    if(NOT TARGET PkgConfig::CAIRO)
        find_path(CAIRO_INCLUDE_DIR cairo.h PATH_SUFFIXES cairo REQUIRED)
        find_library(CAIRO_LIBRARY NAMES cairo REQUIRED)
        file(STRINGS "${CAIRO_INCLUDE_DIR}/cairo-version.h" cairo_major_line REGEX "^#define CAIRO_VERSION_MAJOR")
        file(STRINGS "${CAIRO_INCLUDE_DIR}/cairo-version.h" cairo_minor_line REGEX "^#define CAIRO_VERSION_MINOR")
        if(NOT cairo_major_line OR NOT cairo_minor_line)
            message(FATAL_ERROR "Cannot determine Cairo version")
        endif()
        string(REGEX MATCH "[0-9]+$" cairo_major "${cairo_major_line}")
        string(REGEX MATCH "[0-9]+$" cairo_minor "${cairo_minor_line}")
        if("${cairo_major}.${cairo_minor}" VERSION_LESS 1.18)
            message(FATAL_ERROR "Cairo 1.18 or newer is required")
        endif()
        add_library(cairo_external UNKNOWN IMPORTED)
        set_target_properties(cairo_external PROPERTIES
            IMPORTED_LOCATION "${CAIRO_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${CAIRO_INCLUDE_DIR}")
        set(cairo_target cairo_external)
    else()
        set(cairo_target PkgConfig::CAIRO)
    endif()
endif()

if(WIN32)
    enable_language(RC)
    set(backend portable/windows.c portable/windows_performance.cpp portable/applications_windows.c taskmgr-portable.rc)
elseif(APPLE)
    enable_language(OBJC)
    set(backend portable/macos.c portable/macos_performance.cpp portable/applications_macos.m)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DESKTOP REQUIRED IMPORTED_TARGET xcb wayland-client)
    find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
    set(protocol "${CMAKE_CURRENT_SOURCE_DIR}/portable/protocols/plasma-window-management.xml")
    set(protocol_header "${CMAKE_CURRENT_BINARY_DIR}/taskmgr-plasma-client.h")
    set(protocol_code "${CMAKE_CURRENT_BINARY_DIR}/taskmgr-plasma-protocol.c")
    add_custom_command(OUTPUT "${protocol_header}" "${protocol_code}"
        COMMAND "${WAYLAND_SCANNER}" client-header "${protocol}" "${protocol_header}"
        COMMAND "${WAYLAND_SCANNER}" private-code "${protocol}" "${protocol_code}"
        DEPENDS "${protocol}" VERBATIM)
    set(backend portable/linux/snapshot.cpp portable/applications_linux.c portable/applications_x11.c
        "${protocol_header}" "${protocol_code}")
else()
    message(FATAL_ERROR "Supported systems: Linux, macOS and Windows")
endif()

add_library(opentaskman_core INTERFACE)
target_compile_features(opentaskman_core INTERFACE cxx_std_20)
target_include_directories(opentaskman_core INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(opentaskman_linux STATIC
        portable/linux/reading.cpp portable/linux/processes.cpp
        portable/linux/metrics.cpp portable/linux/network.cpp)
    target_link_libraries(opentaskman_linux PUBLIC opentaskman_core)
    target_include_directories(opentaskman_linux PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/portable")
endif()

if(WIN32)
    add_library(opentaskman_process_control STATIC portable/windows_control.cpp)
    target_link_libraries(opentaskman_process_control PRIVATE ntdll)
elseif(APPLE)
    add_library(opentaskman_process_control STATIC portable/macos_control.cpp)
else()
    add_library(opentaskman_process_control STATIC portable/linux/control.cpp)
    target_link_libraries(opentaskman_process_control PRIVATE opentaskman_linux SDL3::SDL3)
endif()
target_include_directories(opentaskman_process_control PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/portable")
target_link_libraries(opentaskman_process_control PUBLIC opentaskman_core)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(WINE_BRIDGE_CXX x86_64-w64-mingw32-g++)
    if(WINE_BRIDGE_CXX)
        enable_language(ASM)
        set(wine_bridge "${CMAKE_CURRENT_BINARY_DIR}/opentaskman-wine-channels.exe")
        set(wine_payload "${CMAKE_CURRENT_BINARY_DIR}/wine_channel_payload.S")
        configure_file(portable/linux/wine_channel_payload.S.in "${wine_payload}" @ONLY)
        add_custom_command(OUTPUT "${wine_bridge}"
            COMMAND "${WINE_BRIDGE_CXX}" -std=c++20 -O2 -static -s
                "-I${CMAKE_CURRENT_SOURCE_DIR}/include"
                "${CMAKE_CURRENT_SOURCE_DIR}/portable/wine_channel_bridge.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/portable/windows_control.cpp"
                -lntdll -o "${wine_bridge}"
            DEPENDS portable/wine_channel_bridge.cpp portable/wine_bridge_protocol.hpp
                    portable/windows_control.cpp portable/process_control.hpp
                    include/opentaskman/core/models.hpp include/opentaskman/core/result.hpp
                    include/opentaskman/core/providers.hpp
            VERBATIM)
        set_source_files_properties("${wine_payload}" PROPERTIES OBJECT_DEPENDS "${wine_bridge}")
        target_sources(opentaskman_process_control PRIVATE "${wine_payload}")
        target_compile_definitions(opentaskman_process_control PRIVATE OPENTASKMAN_EMBED_WINE_BRIDGE)
    endif()
endif()

if(WIN32)
    add_library(opentaskman_native_network STATIC portable/windows_network.cpp)
    target_link_libraries(opentaskman_native_network PRIVATE iphlpapi ws2_32)
elseif(APPLE)
    add_library(opentaskman_native_network STATIC portable/macos_network.cpp)
endif()
if(TARGET opentaskman_native_network)
    target_include_directories(opentaskman_native_network PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/portable")
    target_link_libraries(opentaskman_native_network PUBLIC opentaskman_core)
endif()

add_library(opentaskman_sessions STATIC portable/native_sessions.cpp)
if(WIN32)
    target_sources(opentaskman_sessions PRIVATE portable/windows_sessions.cpp)
    target_link_libraries(opentaskman_sessions PRIVATE wtsapi32)
else()
    target_sources(opentaskman_sessions PRIVATE portable/unix_sessions.cpp)
    target_link_libraries(opentaskman_sessions PRIVATE ${CMAKE_DL_LIBS})
endif()
target_include_directories(opentaskman_sessions PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/portable")
target_link_libraries(opentaskman_sessions PUBLIC opentaskman_core Threads::Threads)

add_library(opentaskman_render STATIC portable/cairo_frame.cpp)
target_include_directories(opentaskman_render PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/portable")
target_link_libraries(opentaskman_render PUBLIC ${sdl_target} ${cairo_target})

add_library(opentaskman_gui_data STATIC
    portable/snapshot_worker.cpp portable/network_table.cpp portable/performance_history.cpp portable/launch_command.cpp portable/process_tree.cpp
    portable/process.c portable/applications.c)
set_target_properties(opentaskman_gui_data PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(opentaskman_gui_data PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/portable")
target_link_libraries(opentaskman_gui_data PUBLIC opentaskman_core Threads::Threads)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS docs/user-guide.md)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/docs/user-guide.md" help_content)
configure_file(portable/help_content.hpp.in help_content.hpp @ONLY)

add_executable(taskmgr WIN32
    portable/main.cpp portable/collect_system.cpp portable/host_info.cpp
    portable/dialog_window.cpp portable/run_dialog.cpp portable/about_dialog.cpp portable/help_dialog.cpp ${backend})
target_include_directories(taskmgr PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
set_target_properties(taskmgr PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(taskmgr PRIVATE opentaskman_render opentaskman_gui_data opentaskman_process_control opentaskman_sessions)
if(TARGET opentaskman_native_network)
    target_link_libraries(taskmgr PRIVATE opentaskman_native_network)
endif()
if(MSVC)
    target_compile_options(taskmgr PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
endif()
if(WIN32)
    set_source_files_properties(taskmgr-portable.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/taskmgr-portable.manifest")
    target_link_libraries(taskmgr PRIVATE psapi advapi32 dwmapi pdh)
elseif(APPLE)
    set_target_properties(taskmgr PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "OpenTaskMan"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.meizfl.opentaskman")
    if(OPENTASKMAN_MACOS_STATIC_PREFIX)
        add_custom_command(TARGET taskmgr POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${static_prefix}/licenses"
                "$<TARGET_BUNDLE_CONTENT_DIR:taskmgr>/Resources/Licenses"
            VERBATIM)
    endif()
    find_library(APPKIT AppKit REQUIRED)
    target_link_libraries(taskmgr PRIVATE "${APPKIT}")
else()
    target_include_directories(taskmgr PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(taskmgr PRIVATE PkgConfig::DESKTOP opentaskman_linux)
    target_compile_definitions(taskmgr PRIVATE OPENTASKMAN_USE_LINUX_PROVIDER)
endif()

option(BUILD_TESTING "Build OpenTaskMan tests" OFF)
include(CTest)
if(BUILD_TESTING)
    find_package(Catch2 3.8.1 EXACT CONFIG QUIET)
    if(NOT Catch2_FOUND)
        include(FetchContent)
        if(POLICY CMP0135)
            cmake_policy(SET CMP0135 NEW)
        endif()
        FetchContent_Declare(Catch2
            URL https://codeload.github.com/catchorg/Catch2/tar.gz/refs/tags/v3.8.1
            URL_HASH SHA256=18b3f70ac80fccc340d8c6ff0f339b2ae64944782f8d2fca2bd705cf47cadb79)
        FetchContent_MakeAvailable(Catch2)
    endif()
    add_executable(opentaskman_core_tests tests/core_contracts_test.cpp)
    target_link_libraries(opentaskman_core_tests PRIVATE opentaskman_core Catch2::Catch2WithMain)
    add_test(NAME core_contracts COMMAND opentaskman_core_tests)
    if(TARGET opentaskman_linux)
        add_executable(opentaskman_linux_tests tests/linux_backend_test.cpp)
        target_link_libraries(opentaskman_linux_tests PRIVATE opentaskman_linux Catch2::Catch2WithMain)
        add_test(NAME linux_backend COMMAND opentaskman_linux_tests)
    endif()
    if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(opentaskman_process_control_tests tests/process_control_test.cpp)
        target_link_libraries(opentaskman_process_control_tests PRIVATE opentaskman_process_control Catch2::Catch2WithMain)
        if(WIN32)
            add_executable(opentaskman_control_child tests/process_control_child.cpp)
            add_dependencies(opentaskman_process_control_tests opentaskman_control_child)
            target_link_libraries(opentaskman_process_control_tests PRIVATE advapi32)
        else()
            target_link_libraries(opentaskman_process_control_tests PRIVATE opentaskman_linux)
        endif()
        add_test(NAME process_control COMMAND opentaskman_process_control_tests)
        set_tests_properties(process_control PROPERTIES TIMEOUT 20)
    endif()
    if(TARGET opentaskman_native_network)
        add_executable(opentaskman_native_network_tests tests/native_network_test.cpp)
        target_link_libraries(opentaskman_native_network_tests PRIVATE opentaskman_native_network Catch2::Catch2WithMain)
        add_test(NAME native_network COMMAND opentaskman_native_network_tests)
    endif()
    add_executable(opentaskman_session_tests tests/session_test.cpp)
    target_link_libraries(opentaskman_session_tests PRIVATE opentaskman_sessions Catch2::Catch2WithMain)
    add_test(NAME sessions COMMAND opentaskman_session_tests)
    add_executable(opentaskman_render_tests tests/cairo_frame_test.cpp)
    target_link_libraries(opentaskman_render_tests PRIVATE opentaskman_render Catch2::Catch2WithMain)
    add_test(NAME cairo_frame COMMAND opentaskman_render_tests)
    add_executable(opentaskman_gui_data_tests tests/gui_data_test.cpp tests/performance_test.cpp)
    target_link_libraries(opentaskman_gui_data_tests PRIVATE opentaskman_gui_data Catch2::Catch2WithMain)
    add_test(NAME gui_data COMMAND opentaskman_gui_data_tests)
    set_tests_properties(gui_data PROPERTIES TIMEOUT 15)
    add_test(NAME app_smoke COMMAND taskmgr --smoke-test)
    set_tests_properties(app_smoke PROPERTIES
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software")
endif()

find_package(Doxygen QUIET)
if(Doxygen_FOUND)
    set(DOXYGEN_EXTRACT_ALL NO)
    doxygen_add_docs(api_docs portable/cairo_frame.hpp include/opentaskman/core
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Generate the OpenTaskMan API reference")
endif()
