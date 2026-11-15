# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(zeesdr_engine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # scripts/check-no-imgui.ps1 reads compile_commands.json

# One output dir so zeesdr_core.dll, module DLLs, vcpkg DLLs and test/CLI executables sit together.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Core dependencies (vcpkg; volk from the overlay port in engine/vcpkg-ports)
find_package(Volk CONFIG REQUIRED)
find_package(FFTW3f CONFIG REQUIRED)
find_package(zstd CONFIG REQUIRED)

# rtlsdr-blog (overlay port): rtlsdr::rtlsdr, used by the RTL-SDR source module and test_deps
option(ZEESDR_REQUIRE_SDR_DEPS "Require rtlsdr-blog (vcpkg overlay port)" ON)
if(ZEESDR_REQUIRE_SDR_DEPS)
    find_package(rtlsdr CONFIG REQUIRED)
endif()

# Variables consumed by engine/sdrpp/sdrpp_module.cmake (in-tree module builds)
set(SDRPP_CORE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/sdrpp/core/src")
set(SDRPP_MODULE_CMAKE "${CMAKE_CURRENT_SOURCE_DIR}/sdrpp/sdrpp_module.cmake")
if(MSVC)
    set(SDRPP_MODULE_COMPILER_FLAGS /EHsc /utf-8)
endif()

# Phase 0 modules (ported in Tasks 9-12). OFF until ported so the core builds alone.
option(OPT_BUILD_FILE_SOURCE "Build the File source module" OFF)
option(OPT_BUILD_RTL_SDR_SOURCE "Build the RTL-SDR source module" OFF)
option(OPT_BUILD_RADIO "Build the Radio decoder module" OFF)
option(OPT_BUILD_AUDIO_SINK "Build the Audio sink module" OFF)

enable_testing()
add_subdirectory(zeesdr)

if(OPT_BUILD_FILE_SOURCE)
    add_subdirectory(sdrpp/source_modules/file_source)
endif()
if(OPT_BUILD_RTL_SDR_SOURCE)
    add_subdirectory(sdrpp/source_modules/rtl_sdr_source)
endif()
if(OPT_BUILD_RADIO)
    add_subdirectory(sdrpp/decoder_modules/radio)
endif()
if(OPT_BUILD_AUDIO_SINK)
    add_subdirectory(sdrpp/sink_modules/audio_sink)
endif()

add_subdirectory(tests)

# Guard: zeesdr_support holds process-wide singletons and must only be linked into zeesdr_core.
function(zeesdr_check_support_links dir)
    get_property(targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t IN LISTS targets)
        get_target_property(libs ${t} LINK_LIBRARIES)
        if(libs AND NOT t STREQUAL "zeesdr_core" AND "zeesdr_support" IN_LIST libs)
            message(FATAL_ERROR "${t} links zeesdr_support; link zeesdr_core instead (one copy of the singletons)")
        endif()
    endforeach()
    get_property(subdirs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
    foreach(d IN LISTS subdirs)
        zeesdr_check_support_links(${d})
    endforeach()
endfunction()
zeesdr_check_support_links(${CMAKE_CURRENT_SOURCE_DIR})
