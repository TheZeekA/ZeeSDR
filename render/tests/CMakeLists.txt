# SPDX-License-Identifier: GPL-3.0-or-later
# Render tests. gtest executables are registered only through zsr_add_gtest() (cmake/zsr_testing.cmake: TIMEOUT,
# DISCOVERY_MODE PRE_TEST, no_crash_dialogs.cpp). Every plain add_test is followed by a TIMEOUT.
find_package(GTest CONFIG REQUIRED)

# The C ABI through zeesdr_render.dll only. abi_c_compile.c checks that zeesdr_render.h compiles as C11.
add_executable(zsr_abi_tests test_abi_basics.cpp test_abi_lifecycle.cpp test_abi_display.cpp test_abi_hostdata.cpp test_abi_input.cpp
    abi_c_compile.c)
set_target_properties(zsr_abi_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_include_directories(zsr_abi_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zsr_abi_tests PRIVATE zeesdr_render zsr_compile_options dwmapi user32 GTest::gtest GTest::gtest_main)
zsr_add_gtest(zsr_abi_tests)

# Pure-C++ core (no D3D, no GPU) and the embedded shader bytecode.
add_executable(zsr_unit_tests test_shaders.cpp test_view.cpp test_motion.cpp test_layout.cpp test_passband.cpp test_format.cpp test_palette.cpp test_auto_levels.cpp test_ring_reader.cpp test_host_data.cpp test_interaction.cpp test_abi_layout.cpp)
target_link_libraries(zsr_unit_tests PRIVATE zsr_core zsr_shaders zsr_compile_options GTest::gtest GTest::gtest_main)
zsr_add_gtest(zsr_unit_tests LABELS unit)

# zeesdr_render.dll must not import zeesdr_core.dll or d3dcompiler (dumpbin found at configure time, R21).
find_program(ZSR_DUMPBIN dumpbin)
add_test(NAME Render.NoForbiddenImports
    COMMAND ${CMAKE_COMMAND} -DDLL=$<TARGET_FILE:zeesdr_render> -DDUMPBIN=${ZSR_DUMPBIN}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_dependents.cmake)
set_tests_properties(Render.NoForbiddenImports PROPERTIES TIMEOUT 60)

# D3D11 device, targets, render thread and goldens on WARP (ZSR_TEST_ADAPTER). The ABI (zsr_abi_static, ZSR_STATIC)
# and the internal seams (zsr::internalRenderer) together. Labels are per executable, so the whole exe is
# gpu;golden and scripts/update-render-goldens.ps1 selects by -R (R18).
add_executable(zsr_gpu_tests test_device.cpp test_waterfall.cpp test_levels_gpu.cpp test_spectrum.cpp test_overlays.cpp test_text.cpp test_snapshot.cpp test_stats.cpp test_final_review.cpp support/golden.cpp support/scene.cpp)
target_include_directories(zsr_gpu_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(zsr_gpu_tests PRIVATE
    ZSR_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden"
    ZSR_GOLDEN_OUT_DIR="${CMAKE_BINARY_DIR}/golden_out"
    ZSR_DEMO_DATA_DIR="${PROJECT_SOURCE_DIR}/../tools/zeesdr-waterfall-demo/data")
target_link_libraries(zsr_gpu_tests PRIVATE zsr_abi_static zsr_gpu zsr_engine_headers zsr_compile_options
    GTest::gtest GTest::gtest_main)
zsr_add_gtest(zsr_gpu_tests LABELS gpu golden)

# The 4K frame-time benchmark (P19, R30): its own executable so `ctest -L bench` runs it alone. It is not excluded from the
# default invocation: CI runs it on WARP with ZSR_BENCH_FRAMES=60 (report only; the 2 ms threshold needs
# ZSR_BENCH_ENFORCE=1 on a hardware adapter).
add_executable(zsr_bench test_bench.cpp)
target_include_directories(zsr_bench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zsr_bench PRIVATE zsr_abi_static zsr_gpu zsr_engine_headers zsr_compile_options
    GTest::gtest GTest::gtest_main)
zsr_add_gtest(zsr_bench LABELS bench TIMEOUT 600)

# The Win32 waterfall demo's self-test (Task 15, R12, R32): a fresh config dir (fixture), the synthetic IQ file, an
# offscreen WARP target, and a double-click that must come back from the engine as a VFO_CHANGED near +200 kHz.
# Registered only when the demo is built (superbuild; tools/zeesdr-waterfall-demo is added before this directory).
# ZEESDR_MODULES_DIR is engine-directory scope, so the modules path is spelled out.
if(TARGET zeesdr-waterfall-demo)
    add_test(NAME Demo.CleanConfig COMMAND ${CMAKE_COMMAND} -E rm -rf ${CMAKE_CURRENT_BINARY_DIR}/demo_cfg)
    set_tests_properties(Demo.CleanConfig PROPERTIES FIXTURES_SETUP DemoCfg TIMEOUT 30)
    add_test(NAME Demo.SelfTest
        COMMAND $<TARGET_FILE:zeesdr-waterfall-demo> --synth --offscreen --adapter warp --self-test 60
            --config ${CMAKE_CURRENT_BINARY_DIR}/demo_cfg --modules ${CMAKE_BINARY_DIR}/bin/modules)
    set_tests_properties(Demo.SelfTest PROPERTIES FIXTURES_REQUIRED DemoCfg TIMEOUT 120 RESOURCE_LOCK DemoSynth)
    # The same self-test on a machine without any audio endpoint (CI runners): ZEESDR_DEMO_FAKE_NO_AUDIO_DEVICES makes
    # RtAudio enumerate no device, and the demo fails if the audio sink's COM initialisation is undone on another thread
    # (final review item 17).
    add_test(NAME Demo.SelfTestNoAudioDevice
        COMMAND ${CMAKE_COMMAND} -E env ZEESDR_DEMO_FAKE_NO_AUDIO_DEVICES=1
            $<TARGET_FILE:zeesdr-waterfall-demo> --synth --offscreen --adapter warp --self-test 60
            --config ${CMAKE_CURRENT_BINARY_DIR}/demo_noaudio_cfg --modules ${CMAKE_BINARY_DIR}/bin/modules)
    set_tests_properties(Demo.SelfTestNoAudioDevice PROPERTIES TIMEOUT 120 RESOURCE_LOCK DemoSynth
        FAIL_REGULAR_EXPRESSION "CRASH|test seam: FAIL")
    # --self-test is capped at one day (final review item 14c): a huge value is refused before anything starts.
    add_test(NAME Demo.SelfTestRejectsHugeTimeout
        COMMAND $<TARGET_FILE:zeesdr-waterfall-demo> --synth --offscreen --adapter warp --self-test 1e9
            --config ${CMAKE_CURRENT_BINARY_DIR}/demo_huge_cfg --modules ${CMAKE_BINARY_DIR}/bin/modules)
    set_tests_properties(Demo.SelfTestRejectsHugeTimeout PROPERTIES TIMEOUT 60 RESOURCE_LOCK DemoSynth
        PASS_REGULAR_EXPRESSION "--self-test needs a number of seconds in .0, 86400.")
    # --self-test deletes only the engine's own config files, never a directory or a foreign file (a cmake -P test).
    add_test(NAME Demo.SelfTestKeepsForeignFiles
        COMMAND ${CMAKE_COMMAND} -DDEMO=$<TARGET_FILE:zeesdr-waterfall-demo> -DMODULES=${CMAKE_BINARY_DIR}/bin/modules
            -DDIR=${CMAKE_CURRENT_BINARY_DIR}/demo_keep_cfg -P ${CMAKE_CURRENT_SOURCE_DIR}/demo_keep_files.cmake)
    set_tests_properties(Demo.SelfTestKeepsForeignFiles PROPERTIES TIMEOUT 120 RESOURCE_LOCK DemoSynth)
endif()
