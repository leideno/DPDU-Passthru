cmake_minimum_required(VERSION 3.16)
project("D-PDU Passthru" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Avoid requiring the VC++ Redistributable on the target machine when using MSVC.
option(MSVC_STATIC_CRT "Link the MSVC runtime statically" ON)
if(MSVC AND MSVC_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Tech2Win and J2534 interfaces are 32-bit. Configure with a 32-bit toolchain
# (e.g. "-A Win32" with MSVC Build Tools, or MinGW-w64 i686).
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(WARNING "Building a 64-bit DLL; Tech2Win requires a 32-bit (Win32) build.")
endif()

set(BUILD_VERSION "${DPDU_BUILD_VERSION}" CACHE STRING "Version string embedded in DPDUPassthru.dll")
if(NOT BUILD_VERSION)
    find_package(Git QUIET)
    if(GIT_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" describe --tags --always --dirty
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
            OUTPUT_VARIABLE BUILD_VERSION
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    endif()
endif()
if(NOT BUILD_VERSION)
    set(BUILD_VERSION "dev")
endif()
configure_file(driver/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h" @ONLY)

file(GLOB DRIVER_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/driver/*.cpp")
list(REMOVE_ITEM DRIVER_CORE_SOURCES
    "${CMAKE_SOURCE_DIR}/driver/pch.cpp"
    "${CMAKE_SOURCE_DIR}/driver/dllmain.cpp")

set(DRIVER_DEFINITIONS WIN32 UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)

add_library(driver SHARED
    ${DRIVER_CORE_SOURCES}
    driver/dllmain.cpp
    driver/j2534/shim_loader.cpp)
target_include_directories(driver PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${CMAKE_SOURCE_DIR}/driver")
target_compile_definitions(driver PRIVATE ${DRIVER_DEFINITIONS})
target_link_libraries(driver PRIVATE gdi32 comdlg32)
set_target_properties(driver PROPERTIES
    PREFIX ""
    OUTPUT_NAME "DPDUPassthru"
    SUFFIX ".dll"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

if(MSVC)
    # .def supplies the ordinal-based, undecorated __stdcall exports.
    target_link_options(driver PRIVATE "/DEF:${CMAKE_SOURCE_DIR}/driver/dpdu.def")
else()
    # MinGW: dllexport + --kill-at produces undecorated exports.
    target_compile_definitions(driver PRIVATE DRIVER_EXPORTS)
    target_compile_options(driver PRIVATE
        -Wno-missing-field-initializers -Wno-unused-parameter)
    target_link_options(driver PRIVATE
        "LINKER:--kill-at"
        -static -static-libgcc -static-libstdc++)
endif()

option(BUILD_CONFIG_TOOL "Build the settings configuration utility (DPDUConfig.exe)" ON)
if(WIN32 AND BUILD_CONFIG_TOOL)
    add_executable(ConfigApp WIN32
        driver/driver-config-tool/ConfigApp.cpp
        driver/driver-config-tool/ConfigApp.rc)
    target_compile_definitions(ConfigApp PRIVATE ${DRIVER_DEFINITIONS})
    target_link_libraries(ConfigApp PRIVATE comctl32)
    set_target_properties(ConfigApp PROPERTIES
        OUTPUT_NAME "DPDUConfig"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    if(NOT MSVC)
        target_link_options(ConfigApp PRIVATE
            -municode -static -static-libgcc -static-libstdc++)
    endif()
endif()

add_executable(Install-DPDUPassthru WIN32
    installer/Install-DPDUPassthru.cpp
    installer/Install-DPDUPassthru.rc
    installer/Install-DPDUPassthru.ico)
target_compile_definitions(Install-DPDUPassthru PRIVATE ${DRIVER_DEFINITIONS})
set_target_properties(Install-DPDUPassthru PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(NOT MSVC)
    target_link_options(Install-DPDUPassthru PRIVATE
        -municode -static -static-libgcc -static-libstdc++)
endif()
target_link_libraries(Install-DPDUPassthru PRIVATE ole32 shell32 uuid)
install(TARGETS Install-DPDUPassthru RUNTIME DESTINATION .)

option(BUILD_TESTS "Build the unit test suite" ON)
if(BUILD_TESTS)
    enable_testing()
    file(GLOB TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/driver/tests/*.cpp")

    add_executable(protocol_tests
        ${DRIVER_CORE_SOURCES}
        ${TEST_SOURCES})
    target_include_directories(protocol_tests PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
        "${CMAKE_SOURCE_DIR}/driver"
        "${CMAKE_SOURCE_DIR}/driver/tests")
    target_compile_definitions(protocol_tests PRIVATE ${DRIVER_DEFINITIONS})
    target_link_libraries(protocol_tests PRIVATE gdi32 comdlg32)
    add_test(NAME protocol_tests COMMAND protocol_tests)
endif()

install(TARGETS driver RUNTIME DESTINATION .)
