# SPDX-License-Identifier: GPL-3.0-or-later
find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

# All test executables link zeesdr_core (never zeesdr_support): the DLL owns the settings/VFO/FFT/event singletons.
# They run from bin/ (CMAKE_RUNTIME_OUTPUT_DIRECTORY) where zeesdr_core.dll and the vcpkg DLLs are placed.

# Unit tests that do not go through the C ABI. test_engine_init uses the engine directly (its own one init).
add_executable(zeesdr_tests
    test_smoke.cpp test_signal.cpp test_registry.cpp test_visible_when.cpp test_lint.cpp
    test_vfo_registry.cpp test_engine_init.cpp test_fft_ring.cpp test_event_bus.cpp test_config.cpp test_log_forwarder.cpp
    test_tuner.cpp test_telemetry.cpp)
target_link_libraries(zeesdr_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
if(ZEESDR_REQUIRE_SDR_DEPS)
    target_sources(zeesdr_tests PRIVATE test_deps.cpp)
    target_link_libraries(zeesdr_tests PRIVATE rtlsdr::rtlsdr)
endif()
target_sources(zeesdr_tests PRIVATE support/no_crash_dialogs.cpp)
gtest_discover_tests(zeesdr_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_tests> DISCOVERY_MODE PRE_TEST)

# C ABI against one live engine per process (global gtest environment: zse_init once, zse_shutdown at the end).
# abi_c_compile.c checks that zeesdr_engine.h compiles as C.
add_executable(zeesdr_abi_tests test_engine_abi.cpp test_abi_events_v2.cpp test_abi_sources.cpp test_abi_settings_v2.cpp test_abi_c_compile.cpp abi_c_compile.c)
set_target_properties(zeesdr_abi_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_link_libraries(zeesdr_abi_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
target_sources(zeesdr_abi_tests PRIVATE support/no_crash_dialogs.cpp)
gtest_discover_tests(zeesdr_abi_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_abi_tests> DISCOVERY_MODE PRE_TEST)

# Engine lifecycle through the C ABI (before init, init twice, unicode config path checked after shutdown).
# Each test needs a fresh process; ctest runs every discovered test in its own process.
add_executable(zeesdr_abi_lifecycle_tests test_engine_abi_lifecycle.cpp)
target_link_libraries(zeesdr_abi_lifecycle_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
target_sources(zeesdr_abi_lifecycle_tests PRIVATE support/no_crash_dialogs.cpp)
gtest_discover_tests(zeesdr_abi_lifecycle_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_abi_lifecycle_tests> DISCOVERY_MODE PRE_TEST)

# Module test support: synthetic IQ recordings (WAV), the "Capture" audio sink provider, tone measurements.
add_library(zeesdr_test_support STATIC support/iq_wav.cpp support/capture_sink.cpp)
target_link_libraries(zeesdr_test_support PUBLIC zeesdr_core)
target_include_directories(zeesdr_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(zeesdr_test_support PUBLIC cxx_std_20)

# Ported SDR++ modules against one live engine per process that loads the real module DLLs from
# ZEESDR_MODULES_DIR (engine/CMakeLists.txt). The engine loads the modules named in its default config and skips
# those not built. Kept apart from zeesdr_abi_tests, whose engine deliberately runs without modules.
add_executable(zeesdr_module_tests module_env.cpp test_file_source.cpp test_radio_golden.cpp test_audio_sink.cpp test_rtl_sdr.cpp
    test_module_schemas.cpp test_instances.cpp)
# overload_meter.h is private to the rtl_sdr_source module sources; the test includes it directly.
target_include_directories(zeesdr_module_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/source_modules/rtl_sdr_source/src)
target_link_libraries(zeesdr_module_tests PRIVATE zeesdr_core zeesdr_test_support GTest::gtest GTest::gtest_main)
target_compile_definitions(zeesdr_module_tests PRIVATE ZEESDR_TEST_MODULES_DIR="${ZEESDR_MODULES_DIR}")
foreach(m IN LISTS ZEESDR_MODULE_TARGETS)
    add_dependencies(zeesdr_module_tests ${m})
endforeach()
target_sources(zeesdr_module_tests PRIVATE support/no_crash_dialogs.cpp)
gtest_discover_tests(zeesdr_module_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_module_tests> DISCOVERY_MODE PRE_TEST)

# zeesdr-cli (tools/zeesdr-cli) run as a child process.
add_executable(zeesdr_cli_tests test_cli.cpp)
target_link_libraries(zeesdr_cli_tests PRIVATE zeesdr_core zeesdr_test_support GTest::gtest GTest::gtest_main)
target_compile_definitions(zeesdr_cli_tests PRIVATE ZEESDR_CLI_EXE="$<TARGET_FILE:zeesdr-cli>"
                           ZEESDR_TEST_MODULES_DIR="${ZEESDR_MODULES_DIR}")
add_dependencies(zeesdr_cli_tests zeesdr-cli)
foreach(m IN LISTS ZEESDR_MODULE_TARGETS)
    add_dependencies(zeesdr_cli_tests ${m})
endforeach()
target_sources(zeesdr_cli_tests PRIVATE support/no_crash_dialogs.cpp)
gtest_discover_tests(zeesdr_cli_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_cli_tests> DISCOVERY_MODE PRE_TEST)

if(MSVC)
    target_compile_options(zeesdr_test_support PRIVATE /utf-8)
    foreach(t zeesdr_tests zeesdr_abi_tests zeesdr_abi_lifecycle_tests zeesdr_module_tests zeesdr_cli_tests)
        target_compile_options(${t} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
    endforeach()
endif()
