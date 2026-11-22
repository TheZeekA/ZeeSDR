# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(zeesdr_engine VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# No C++20 modules are used. Scanning adds ninja dyndep files, and a stale one makes ninja hit an internal
# assert (build.cc:423) after a failed compile; on Windows that opens a modal Abort/Retry dialog.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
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

# Phase 0 modules (ported in Tasks 9-12). Each stays OFF until it is ported.
option(OPT_BUILD_FILE_SOURCE "Build the File source module" ON)
option(OPT_BUILD_RTL_SDR_SOURCE "Build the RTL-SDR source module" ON)
option(OPT_BUILD_RADIO "Build the Radio decoder module" ON)
option(OPT_BUILD_AUDIO_SINK "Build the Audio sink module" ON)
option(OPT_BUILD_RTL_TCP_SOURCE "Build the RTL-TCP source module (Phase 1d)" ON)
option(OPT_BUILD_RECORDER "Build the recorder module (Phase 3a)" ON)
option(OPT_BUILD_SCANNER "Build the scanner module (Phase 3a)" ON)
option(OPT_BUILD_RIGCTL_SERVER "Build the rigctl server module (Phase 3b)" ON)
option(OPT_BUILD_PAGER_DECODER "Build the POCSAG pager decoder module (Phase 4a)" ON)
option(OPT_BUILD_VOR_RECEIVER "Build the VOR receiver module (Phase 4a)" ON)
option(OPT_BUILD_METEOR_DEMODULATOR "Build the Meteor-M LRPT picture decoder module (Phase 4b)" ON)
option(OPT_BUILD_NETWORK_SINK "Build the network sound output module (Phase 3c)" ON)
option(OPT_BUILD_SSTV_DECODER "Build the analogue SSTV picture decoder module (ZeeSDR own, Phase 4b)" ON)
option(OPT_BUILD_SIGNAL_FINDER "Build the Signal Finder module (ZeeSDR own, Phase 5a)" ON)
option(OPT_BUILD_IQ_EXPORTER "Build the IQ exporter module (Phase 3c)" ON)

enable_testing()
add_subdirectory(zeesdr)

# Module DLLs go to bin/modules (the engine's modulesDir in tests; SDR++'s "./modules" layout), each with the
# third-party DLLs it needs copied next to it so LoadLibraryExW(LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR) finds them
# wherever the host executable lives. zeesdr_core.dll is not copied: the host has already loaded it, and a second
# copy must never be picked up (it owns the process-wide singletons).
set(ZEESDR_MODULES_DIR "${CMAKE_BINARY_DIR}/bin/modules")
set(ZEESDR_MODULE_TARGETS "")
function(zeesdr_module target)
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${ZEESDR_MODULES_DIR}"
        LIBRARY_OUTPUT_DIRECTORY "${ZEESDR_MODULES_DIR}")
    # A custom target, not a POST_BUILD step: the module target belongs to the upstream subdirectory.
    add_custom_target(${target}_dlls ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ZEESDR_MODULES_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<FILTER:$<TARGET_RUNTIME_DLLS:${target}>,EXCLUDE,zeesdr_core\\.dll$>" "${ZEESDR_MODULES_DIR}"
        COMMAND_EXPAND_LISTS
        COMMENT "Copying ${target} dependency DLLs to ${ZEESDR_MODULES_DIR}")
    add_dependencies(${target}_dlls ${target})
    set(ZEESDR_MODULE_TARGETS ${ZEESDR_MODULE_TARGETS} ${target} ${target}_dlls PARENT_SCOPE)
endfunction()

if(OPT_BUILD_FILE_SOURCE)
    add_subdirectory(sdrpp/source_modules/file_source)
    zeesdr_module(file_source)
endif()
if(OPT_BUILD_RTL_SDR_SOURCE)
    add_subdirectory(sdrpp/source_modules/rtl_sdr_source)
    zeesdr_module(rtl_sdr_source)
endif()
if(OPT_BUILD_RADIO)
    add_subdirectory(sdrpp/decoder_modules/radio)
    zeesdr_module(radio)
endif()
if(OPT_BUILD_AUDIO_SINK)
    add_subdirectory(sdrpp/sink_modules/audio_sink)
    zeesdr_module(audio_sink)
endif()
if(OPT_BUILD_RTL_TCP_SOURCE)
    add_subdirectory(sdrpp/source_modules/rtl_tcp_source)
    zeesdr_module(rtl_tcp_source)
endif()
if(OPT_BUILD_RECORDER)
    add_subdirectory(sdrpp/misc_modules/recorder)
    zeesdr_module(recorder)
endif()
if(OPT_BUILD_SCANNER)
    add_subdirectory(sdrpp/misc_modules/scanner)
    zeesdr_module(scanner)
endif()
if(OPT_BUILD_RIGCTL_SERVER)
    add_subdirectory(sdrpp/misc_modules/rigctl_server)
    zeesdr_module(rigctl_server)
endif()
if(OPT_BUILD_PAGER_DECODER)
    add_subdirectory(sdrpp/decoder_modules/pager_decoder)
    zeesdr_module(pager_decoder)
endif()
if(OPT_BUILD_VOR_RECEIVER)
    add_subdirectory(sdrpp/decoder_modules/vor_receiver)
    zeesdr_module(vor_receiver)
endif()
if(OPT_BUILD_METEOR_DEMODULATOR)
    add_subdirectory(sdrpp/decoder_modules/meteor_demodulator)
    zeesdr_module(meteor_demodulator)
endif()
if(OPT_BUILD_NETWORK_SINK)
    add_subdirectory(sdrpp/sink_modules/network_sink)
    zeesdr_module(network_sink)
endif()
if(OPT_BUILD_IQ_EXPORTER)
    add_subdirectory(sdrpp/misc_modules/iq_exporter)
    zeesdr_module(iq_exporter)
endif()

if(OPT_BUILD_SIGNAL_FINDER)
    add_subdirectory(zeesdr_modules/signal_finder)
    zeesdr_module(signal_finder)
endif()
if(OPT_BUILD_SSTV_DECODER)
    add_subdirectory(zeesdr_modules/sstv_decoder)
    zeesdr_module(sstv_decoder)
endif()
add_subdirectory(../tools/zeesdr-cli ${CMAKE_BINARY_DIR}/tools/zeesdr-cli)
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
