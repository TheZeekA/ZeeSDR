# SPDX-License-Identifier: GPL-3.0-or-later
find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

set(LRPT_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/meteor_demodulator/src)
# All test executables link zeesdr_core (never zeesdr_support): the DLL owns the settings/VFO/FFT/event singletons.
# They run from bin/ (CMAKE_RUNTIME_OUTPUT_DIRECTORY) where zeesdr_core.dll and the vcpkg DLLs are placed.
# Every test has a CTest TIMEOUT (gtest tests 120 s; the slowest takes ~15 s) so a hang fails instead of blocking.

# Unit tests that do not go through the C ABI. test_engine_init uses the engine directly (its own one init).
add_executable(zeesdr_tests
    test_smoke.cpp test_signal.cpp test_registry.cpp test_visible_when.cpp test_lint.cpp
    test_vfo_registry.cpp test_engine_init.cpp test_fft_ring.cpp test_event_bus.cpp test_config.cpp test_log_forwarder.cpp
    test_tuner.cpp test_telemetry.cpp test_ring_buffer.cpp test_frame_buffer.cpp test_scan_logic.cpp test_recorder_logic.cpp
    test_net_policy.cpp test_net_listener.cpp test_net_send.cpp test_rigctl_proto.cpp test_dsp_guards.cpp
    test_rds_decoder.cpp test_decoder_output.cpp test_decoders_bundled.cpp test_pocsag_logic.cpp test_pocsag_dsp.cpp test_signal_detector.cpp test_noise_reduction.cpp
    lrpt_link_test.cpp lrpt_image_test.cpp orbit_sgp4_test.cpp orbit_passes_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/radio/src/rds.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/radio/src/rds_region.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/pager_decoder/src/pocsag/pocsag.cpp
    ${LRPT_SRC_DIR}/lrpt/viterbi.cpp ${LRPT_SRC_DIR}/lrpt/sync.cpp ${LRPT_SRC_DIR}/lrpt/derand.cpp ${LRPT_SRC_DIR}/lrpt/rs.cpp
    ${LRPT_SRC_DIR}/lrpt/cadu.cpp ${LRPT_SRC_DIR}/lrpt/mpdu.cpp ${LRPT_SRC_DIR}/lrpt/jpeg_dct.cpp ${LRPT_SRC_DIR}/lrpt/msumr.cpp)
target_link_libraries(zeesdr_tests PRIVATE zeesdr_core zeesdr_net zeesdr_orbit GTest::gtest GTest::gtest_main)
target_compile_definitions(zeesdr_tests PRIVATE ZEESDR_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../test-data")
# Pure logic headers that live with their (unported upstream layout) module sources
target_include_directories(zeesdr_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/misc_modules/scanner/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/misc_modules/recorder/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/misc_modules/rigctl_server/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/radio/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/pager_decoder/src
    ${LRPT_SRC_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../zeesdr_modules/sstv_decoder/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../zeesdr_modules/aprs_decoder/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/vor_receiver/src)
if(ZEESDR_REQUIRE_SDR_DEPS)
    target_sources(zeesdr_tests PRIVATE test_deps.cpp)
    target_link_libraries(zeesdr_tests PRIVATE rtlsdr::rtlsdr)
endif()
target_sources(zeesdr_tests PRIVATE support/no_crash_dialogs.cpp)
gtest_discover_tests(zeesdr_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_tests> DISCOVERY_MODE PRE_TEST
    DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 120)

# C ABI against one live engine per process (global gtest environment: zse_init once, zse_shutdown at the end).
# abi_c_compile.c checks that zeesdr_engine.h compiles as C.
add_executable(zeesdr_abi_tests test_engine_abi.cpp test_abi_events_v2.cpp test_abi_sources.cpp test_abi_settings_v2.cpp test_abi_c_compile.cpp abi_c_compile.c)
set_target_properties(zeesdr_abi_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_link_libraries(zeesdr_abi_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
target_sources(zeesdr_abi_tests PRIVATE support/no_crash_dialogs.cpp)
gtest_discover_tests(zeesdr_abi_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_abi_tests> DISCOVERY_MODE PRE_TEST
    DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 120)

# Engine lifecycle through the C ABI (before init, init twice, unicode config path checked after shutdown).
# Each test needs a fresh process; ctest runs every discovered test in its own process.
add_executable(zeesdr_abi_lifecycle_tests test_engine_abi_lifecycle.cpp)
target_link_libraries(zeesdr_abi_lifecycle_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
target_sources(zeesdr_abi_lifecycle_tests PRIVATE support/no_crash_dialogs.cpp)
# Sources.* copy the bundled module DLLs (all but rtl_sdr_source.dll, replaced by a scripted fake) into a temp dir.
target_compile_definitions(zeesdr_abi_lifecycle_tests PRIVATE ZEESDR_TEST_MODULES_DIR="${ZEESDR_MODULES_DIR}")
foreach(m IN LISTS ZEESDR_MODULE_TARGETS)
    add_dependencies(zeesdr_abi_lifecycle_tests ${m})
endforeach()
gtest_discover_tests(zeesdr_abi_lifecycle_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_abi_lifecycle_tests> DISCOVERY_MODE PRE_TEST
    DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 120)

# Module test support: synthetic IQ recordings (WAV), the "Capture" audio sink provider, tone measurements.
add_library(zeesdr_test_support STATIC support/iq_wav.cpp support/capture_sink.cpp)
target_link_libraries(zeesdr_test_support PUBLIC zeesdr_core)
target_include_directories(zeesdr_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(zeesdr_test_support PUBLIC cxx_std_20)

# Ported SDR++ modules against one live engine per process that loads the real module DLLs from
# ZEESDR_MODULES_DIR (engine/CMakeLists.txt). The engine loads the modules named in its default config and skips
# those not built. Kept apart from zeesdr_abi_tests, whose engine deliberately runs without modules.
add_executable(zeesdr_module_tests module_env.cpp test_file_source.cpp test_radio_golden.cpp test_audio_sink.cpp test_rtl_sdr.cpp
    test_module_schemas.cpp test_instances.cpp test_core_iq.cpp test_rtl_tcp.cpp test_rtl_tcp_source.cpp test_abi_v3.cpp test_scanner.cpp test_recorder.cpp test_rigctl_server.cpp test_pager.cpp test_vor.cpp test_receivers.cpp test_network_sink.cpp test_signal_finder.cpp test_iq_exporter.cpp test_meteor_module.cpp test_sstv.cpp test_aprs.cpp test_satellite_predictor.cpp
    ${LRPT_SRC_DIR}/lrpt/viterbi.cpp ${LRPT_SRC_DIR}/lrpt/sync.cpp ${LRPT_SRC_DIR}/lrpt/derand.cpp ${LRPT_SRC_DIR}/lrpt/rs.cpp
    ${LRPT_SRC_DIR}/lrpt/cadu.cpp ${LRPT_SRC_DIR}/lrpt/mpdu.cpp ${LRPT_SRC_DIR}/lrpt/jpeg_dct.cpp ${LRPT_SRC_DIR}/lrpt/msumr.cpp
    ../sdrpp/source_modules/rtl_tcp_source/src/bounded_tcp.cpp ../sdrpp/decoder_modules/pager_decoder/src/pocsag/pocsag.cpp)
# overload_meter.h (rtl_sdr_source), network_path.h (file_source) and the rtl_tcp units (endpoint.h, rtl_tcp_proto.h,
# bounded_tcp.h; bounded_tcp.cpp is compiled in) are private to the module sources; the tests include them directly.
target_include_directories(zeesdr_module_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/source_modules/rtl_sdr_source/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/misc_modules/scanner/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/source_modules/file_source/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/source_modules/rtl_tcp_source/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/misc_modules/rigctl_server/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/pager_decoder/src
    ${LRPT_SRC_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../zeesdr_modules/sstv_decoder/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../zeesdr_modules/aprs_decoder/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/decoder_modules/vor_receiver/src)
target_link_libraries(zeesdr_module_tests PRIVATE zeesdr_core zeesdr_net zeesdr_orbit zeesdr_test_support GTest::gtest GTest::gtest_main ws2_32)
target_compile_definitions(zeesdr_module_tests PRIVATE ZEESDR_TEST_MODULES_DIR="${ZEESDR_MODULES_DIR}"
    ZEESDR_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../test-data")
foreach(m IN LISTS ZEESDR_MODULE_TARGETS)
    add_dependencies(zeesdr_module_tests ${m})
endforeach()
target_sources(zeesdr_module_tests PRIVATE support/no_crash_dialogs.cpp)
# Tests never make a sound on the speakers: every engine test executable sets ZEESDR_TEST_NO_AUDIO=1 before main
foreach(t zeesdr_tests zeesdr_abi_tests zeesdr_abi_lifecycle_tests zeesdr_module_tests)
    target_sources(${t} PRIVATE support/no_audio.cpp)
endforeach()
gtest_discover_tests(zeesdr_module_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_module_tests> DISCOVERY_MODE PRE_TEST
    DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 120)

# zeesdr-cli (tools/zeesdr-cli) run as a child process.
add_executable(zeesdr_cli_tests test_cli.cpp support/no_audio.cpp)  # zeesdr-cli inherits ZEESDR_TEST_NO_AUDIO
target_link_libraries(zeesdr_cli_tests PRIVATE zeesdr_core zeesdr_test_support GTest::gtest GTest::gtest_main)
target_compile_definitions(zeesdr_cli_tests PRIVATE ZEESDR_CLI_EXE="$<TARGET_FILE:zeesdr-cli>"
                           ZEESDR_TEST_MODULES_DIR="${ZEESDR_MODULES_DIR}")
add_dependencies(zeesdr_cli_tests zeesdr-cli)
foreach(m IN LISTS ZEESDR_MODULE_TARGETS)
    add_dependencies(zeesdr_cli_tests ${m})
endforeach()
target_sources(zeesdr_cli_tests PRIVATE support/no_crash_dialogs.cpp)
gtest_discover_tests(zeesdr_cli_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_cli_tests> DISCOVERY_MODE PRE_TEST
    DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 120)

if(MSVC)
    target_compile_options(zeesdr_test_support PRIVATE /utf-8)
    foreach(t zeesdr_tests zeesdr_abi_tests zeesdr_abi_lifecycle_tests zeesdr_module_tests zeesdr_cli_tests)
        target_compile_options(${t} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
    endforeach()
endif()

# Installed engine consumed out of tree (Phase 1b renderer / C# shell): install to <build>/stage, then configure,
# build and run install_consumer (C11 and C++) against it with the same generator, compilers and build type.
# The toolchain environment the outer build was configured in (the developer shell: INCLUDE, LIB, PATH) is saved
# here, so the inner build also works when ctest is started from a plain shell (it failed there: rc.exe not on PATH).
set(_zs_env_file "${CMAKE_CURRENT_BINARY_DIR}/install_consumer_env.cmake")
set(_zs_env "")
foreach(_v INCLUDE LIB LIBPATH PATH)
    string(APPEND _zs_env "set(ENV{${_v}} [==[$ENV{${_v}}]==])
")
endforeach()
if(NOT "$ENV{INCLUDE}" STREQUAL "")  # a reconfigure from a plain shell keeps the saved one
    file(WRITE "${_zs_env_file}" "${_zs_env}")
endif()
add_test(NAME Install.ConsumerBuilds
    COMMAND ${CMAKE_COMMAND}
        -DBUILD_DIR=${CMAKE_BINARY_DIR}
        -DCONSUMER_SRC=${CMAKE_CURRENT_SOURCE_DIR}/install_consumer
        -DGENERATOR=${CMAKE_GENERATOR}
        -DBUILD_TYPE=$<CONFIG>
        -DC_COMPILER=${CMAKE_C_COMPILER}
        -DCXX_COMPILER=${CMAKE_CXX_COMPILER}
        -DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}
        -DTOOL_ENV=${_zs_env_file}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/install_consumer/run.cmake)
set_tests_properties(Install.ConsumerBuilds PROPERTIES TIMEOUT 900)

# The same consumer sources in-tree against zeesdr::abi (what the Phase 1b render/ target does): they compile with
# only the two ABI headers on the include path (zeesdr_core is linked link-only: no usage requirements).
add_executable(zeesdr_abi_intree_c install_consumer/main.c)
set_target_properties(zeesdr_abi_intree_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_link_libraries(zeesdr_abi_intree_c PRIVATE zeesdr::abi)
add_executable(zeesdr_abi_intree_cxx install_consumer/main_cxx.cpp)
target_link_libraries(zeesdr_abi_intree_cxx PRIVATE zeesdr::abi)
add_test(NAME Abi.InTreeConsumerC COMMAND zeesdr_abi_intree_c)
add_test(NAME Abi.InTreeConsumerCxx COMMAND zeesdr_abi_intree_cxx)
set_tests_properties(Abi.InTreeConsumerC Abi.InTreeConsumerCxx PROPERTIES PASS_REGULAR_EXPRESSION "^3\r?\n$" TIMEOUT 30)
# zeesdr::abi links zeesdr_core link-only, so an in-tree consumer's $<TARGET_RUNTIME_DLLS> lists zeesdr_core.dll and
# its vcpkg DLLs (what the Phase 1b render/ target copies next to its executable).
add_test(NAME Abi.InTreeRuntimeDlls
    COMMAND ${CMAKE_COMMAND} "-DDLLS=$<JOIN:$<TARGET_RUNTIME_DLLS:zeesdr_abi_intree_c>,|>"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/install_consumer/check_runtime_dlls.cmake)
set_tests_properties(Abi.InTreeRuntimeDlls PROPERTIES TIMEOUT 30)

# Third-party notices (Phase 5a): every vcpkg port, NuGet package and vendored tree has an entry in
# licenses/third-party.json (source-only mode; package.ps1 runs the same script on the stage folder).
set(ZEESDR_NOTICES_ARGS "")
if(EXISTS "${CMAKE_BINARY_DIR}/vcpkg_installed/vcpkg/status")
    set(ZEESDR_NOTICES_ARGS -VcpkgInstalled "${CMAKE_BINARY_DIR}/vcpkg_installed")
endif()
add_test(NAME Notices.CoverEveryDependency
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/check-notices.ps1
        ${ZEESDR_NOTICES_ARGS})
set_tests_properties(Notices.CoverEveryDependency PROPERTIES TIMEOUT 120)
