# SPDX-License-Identifier: GPL-3.0-or-later
find_package(GTest CONFIG REQUIRED)

add_executable(zeesdr_tests
    test_smoke.cpp test_signal.cpp test_registry.cpp test_visible_when.cpp test_lint.cpp test_module_schemas.cpp
    test_vfo_registry.cpp test_engine_init.cpp test_fft_ring.cpp)
# zeesdr_core.dll owns the settings/VFO singletons; tests use it rather than a second static copy.
target_link_libraries(zeesdr_tests PRIVATE zeesdr_core GTest::gtest GTest::gtest_main)
if(ZEESDR_REQUIRE_SDR_DEPS)
    target_sources(zeesdr_tests PRIVATE test_deps.cpp)
    target_link_libraries(zeesdr_tests PRIVATE rtlsdr::rtlsdr)
endif()

include(GoogleTest)
# Runs from bin/ (CMAKE_RUNTIME_OUTPUT_DIRECTORY) where zeesdr_core.dll and vcpkg DLLs are placed.
gtest_discover_tests(zeesdr_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_tests>)
