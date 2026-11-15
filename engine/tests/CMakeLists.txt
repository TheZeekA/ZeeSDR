# SPDX-License-Identifier: GPL-3.0-or-later
find_package(GTest CONFIG REQUIRED)

add_executable(zeesdr_tests test_smoke.cpp test_signal.cpp test_registry.cpp test_visible_when.cpp test_lint.cpp test_module_schemas.cpp)
target_link_libraries(zeesdr_tests PRIVATE zeesdr_support GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(zeesdr_tests)
