# SPDX-License-Identifier: GPL-3.0-or-later
find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

# All test executables link zeesdr_core (never zeesdr_support): the DLL owns the settings/VFO/FFT/event singletons.
# They run from bin/ (CMAKE_RUNTIME_OUTPUT_DIRECTORY) where zeesdr_core.dll and the vcpkg DLLs are placed.

# Unit tests that do not go through the C ABI. test_engine_init uses the engine directly (its own one init).
add_executable(zeesdr_tests
    test_smoke.cpp test_signal.cpp test_registry.cpp test_visible_when.cpp test_lint.cpp
    test_vfo_registry.cpp test_engine_init.cpp test_fft_ring.cpp)
target_link_libraries(zeesdr_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
if(ZEESDR_REQUIRE_SDR_DEPS)
    target_sources(zeesdr_tests PRIVATE test_deps.cpp)
    target_link_libraries(zeesdr_tests PRIVATE rtlsdr::rtlsdr)
endif()
gtest_discover_tests(zeesdr_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_tests>)

# C ABI against one live engine per process (global gtest environment: zse_init once, zse_shutdown at the end).
# abi_c_compile.c checks that zeesdr_engine.h compiles as C.
add_executable(zeesdr_abi_tests test_engine_abi.cpp test_abi_c_compile.cpp abi_c_compile.c)
set_target_properties(zeesdr_abi_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_link_libraries(zeesdr_abi_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(zeesdr_abi_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_abi_tests>)

# Engine lifecycle through the C ABI (before init, init twice, unicode config path checked after shutdown).
# Each test needs a fresh process; ctest runs every discovered test in its own process.
add_executable(zeesdr_abi_lifecycle_tests test_engine_abi_lifecycle.cpp)
target_link_libraries(zeesdr_abi_lifecycle_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(zeesdr_abi_lifecycle_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_abi_lifecycle_tests>)

if(MSVC)
    foreach(t zeesdr_tests zeesdr_abi_tests zeesdr_abi_lifecycle_tests)
        target_compile_options(${t} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
    endforeach()
endif()
