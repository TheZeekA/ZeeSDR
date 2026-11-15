# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(zeesdr_engine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Source-built SDR dependencies (overlay ports in engine/vcpkg-ports): Volk::volk, rtlsdr::rtlsdr
option(ZEESDR_REQUIRE_SDR_DEPS "Require libvolk and rtlsdr-blog (vcpkg overlay ports)" ON)
if(ZEESDR_REQUIRE_SDR_DEPS)
    find_package(Volk CONFIG REQUIRED)
    find_package(rtlsdr CONFIG REQUIRED)
endif()

enable_testing()
add_subdirectory(zeesdr)
add_subdirectory(tests)
