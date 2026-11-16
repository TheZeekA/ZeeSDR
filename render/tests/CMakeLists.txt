# SPDX-License-Identifier: GPL-3.0-or-later
# Render tests. gtest executables are registered only through zsr_add_gtest() (cmake/zsr_testing.cmake: TIMEOUT,
# DISCOVERY_MODE PRE_TEST, no_crash_dialogs.cpp). Every plain add_test is followed by a TIMEOUT.
find_package(GTest CONFIG REQUIRED)

# The C ABI through zeesdr_render.dll only. abi_c_compile.c checks that zeesdr_render.h compiles as C11.
# test_shaders.cpp moves to zsr_unit_tests in Task 2.
add_executable(zsr_abi_tests test_abi_basics.cpp abi_c_compile.c test_shaders.cpp)
set_target_properties(zsr_abi_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_link_libraries(zsr_abi_tests PRIVATE zeesdr_render zsr_shaders zsr_compile_options GTest::gtest GTest::gtest_main)
zsr_add_gtest(zsr_abi_tests)

# zeesdr_render.dll must not import zeesdr_core.dll or d3dcompiler (dumpbin found at configure time, R21).
find_program(ZSR_DUMPBIN dumpbin)
add_test(NAME Render.NoForbiddenImports
    COMMAND ${CMAKE_COMMAND} -DDLL=$<TARGET_FILE:zeesdr_render> -DDUMPBIN=${ZSR_DUMPBIN}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_dependents.cmake)
set_tests_properties(Render.NoForbiddenImports PROPERTIES TIMEOUT 60)
