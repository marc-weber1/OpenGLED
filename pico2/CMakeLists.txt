cmake_minimum_required(VERSION 3.20)
option(OPENGLED_HOST_TESTS "Build native DSP/shader tests instead of Pico firmware" OFF)

if(NOT OPENGLED_HOST_TESTS)
    set(PICO_BOARD pico2 CACHE STRING "Pico board")
    if(NOT PICO_SDK_PATH)
        set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}")
    endif()
    if(NOT PICO_SDK_PATH)
        set(PICO_SDK_PATH "${CMAKE_CURRENT_LIST_DIR}/../external/pico-sdk")
    endif()
    get_filename_component(PICO_SDK_PATH "${PICO_SDK_PATH}" ABSOLUTE)
    if(NOT EXISTS "${PICO_SDK_PATH}/external/pico_sdk_import.cmake")
        message(FATAL_ERROR "Pico SDK not found at ${PICO_SDK_PATH}; set -DPICO_SDK_PATH=...")
    endif()
    include("${PICO_SDK_PATH}/external/pico_sdk_import.cmake")
endif()

if(OPENGLED_HOST_TESTS)
    project(OpenGLEDPico2 LANGUAGES CXX)
else()
    project(OpenGLEDPico2 LANGUAGES C CXX ASM)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

file(GLOB bundled_slang LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/../external/slang-*")
list(SORT bundled_slang COMPARE NATURAL ORDER DESCENDING)
find_program(SLANGC NAMES slangc HINTS ${bundled_slang} PATH_SUFFIXES bin REQUIRED)
set(OPENGLED_CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/example-config.yaml" CACHE FILEPATH "Firmware configuration YAML")
get_filename_component(config_yaml "${OPENGLED_CONFIG}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(config_tool "${CMAKE_CURRENT_SOURCE_DIR}/tools/configure.py")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${generated}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${config_yaml}" "${config_tool}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${config_tool}" "${config_yaml}" "${generated}/config.h"
    RESULT_VARIABLE config_result OUTPUT_VARIABLE shader_dir OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT config_result STREQUAL "0")
    message(FATAL_ERROR "Failed to generate Pico configuration: ${config_yaml}")
endif()

file(GLOB shaders CONFIGURE_DEPENDS "${shader_dir}/*.slang")
list(SORT shaders)
if(NOT shaders)
    message(FATAL_ERROR "No .slang effects found in ${shader_dir}")
endif()
set(effect_declarations "")
set(effect_entries "")
foreach(shader IN LISTS shaders)
    get_filename_component(name "${shader}" NAME_WLE)
    if(NOT name MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
        message(FATAL_ERROR "Effect filename must be a C identifier: ${shader}")
    endif()
    set(cpp "${generated}/${name}_effect.cpp")
    if(NOT OPENGLED_HOST_TESTS)
        # The Slang prelude has a platform override for OS-less targets.
        # No desktop OS ABI is needed for our scalar/vector functions.
        set_source_files_properties("${cpp}" PROPERTIES COMPILE_DEFINITIONS SLANG_PLATFORM=1)
    endif()
    add_custom_command(OUTPUT "${cpp}"
        COMMAND "${SLANGC}" "${shader}" -target cpp -whole-program -O2 -o "${cpp}" -depfile "${cpp}.d"
        DEPENDS "${shader}" "${SLANGC}"
        DEPFILE "${cpp}.d"
        COMMENT "Compiling ${name}.slang to C++"
        VERBATIM)
    list(APPEND effect_sources "${cpp}")
    string(APPEND effect_declarations "extern \"C\" ShadeFunction gled_${name};\n")
    string(APPEND effect_entries "    {\"${name}\", &gled_${name}},\n")
endforeach()
file(CONFIGURE OUTPUT "${generated}/effects.h" CONTENT [=[// Generated Slang effect registry.
#pragma once
#include <cstdint>
using ShadeFunction = void(float, float, float, float*, int32_t, int32_t, int32_t, float*, float*, float*);
@effect_declarations@
struct Effect { const char* name; ShadeFunction* shade; };
inline constexpr Effect effects[] = {
@effect_entries@};
]=] @ONLY)

set(dsp "${CMAKE_CURRENT_SOURCE_DIR}/src/audio_bands.cpp")
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties("${dsp}" PROPERTIES COMPILE_OPTIONS "-Werror=double-promotion")
endif()

if(OPENGLED_HOST_TESTS)
    enable_testing()
    # The regression tests exercise the stock wavey shader and use fixed audio fixtures.
    add_executable(opengled_host_tests tests/host.cpp "${dsp}" ${effect_sources})
    target_include_directories(opengled_host_tests PRIVATE "${generated}" src lib/i2s_input)
    add_test(NAME dsp_and_shader COMMAND opengled_host_tests)
    add_test(NAME yaml_profiles COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/config_test.py")
else()
    pico_sdk_init()
    if(NOT PICO_PLATFORM MATCHES "^rp2350-arm")
        message(FATAL_ERROR "Use the Pico 2 (RP2350 Arm Cortex-M33) platform")
    endif()

    add_library(opengled_i2s STATIC lib/i2s_input/i2s_input.cpp)
    target_include_directories(opengled_i2s PUBLIC lib/i2s_input)
    pico_generate_pio_header(opengled_i2s "${CMAKE_CURRENT_SOURCE_DIR}/lib/i2s_input/i2s_rx.pio")
    target_link_libraries(opengled_i2s PUBLIC pico_stdlib hardware_pio hardware_dma hardware_irq hardware_clocks)

    add_executable(opengled_pico2 src/main.cpp "${dsp}" ${effect_sources})
    target_include_directories(opengled_pico2 PRIVATE "${generated}")
    pico_generate_pio_header(opengled_pico2 "${CMAKE_CURRENT_SOURCE_DIR}/src/ws2812.pio")
    target_link_libraries(opengled_pico2 PRIVATE opengled_i2s)
    pico_set_float_implementation(opengled_pico2 pico_vfp)
    pico_enable_stdio_usb(opengled_pico2 1)
    pico_enable_stdio_uart(opengled_pico2 0)
    target_compile_definitions(opengled_pico2 PRIVATE PICO_STDIO_USB_STDOUT_TIMEOUT_US=1000)
    pico_add_extra_outputs(opengled_pico2)
endif()
