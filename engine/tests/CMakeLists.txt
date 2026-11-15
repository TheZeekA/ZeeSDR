# SPDX-License-Identifier: GPL-3.0-or-later
find_package(GTest CONFIG REQUIRED)

add_executable(zeesdr_tests test_smoke.cpp)
target_link_libraries(zeesdr_tests PRIVATE GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(zeesdr_tests)
