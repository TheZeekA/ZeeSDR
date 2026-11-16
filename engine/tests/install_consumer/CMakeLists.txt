# SPDX-License-Identifier: GPL-3.0-or-later
# Out-of-tree consumer of an installed ZeeSDR engine (the way the Phase 1b renderer and the C# shell's native
# glue consume it). Built by run.cmake (CTest Install.ConsumerBuilds) against <build>/stage, and in-tree against
# zeesdr::abi by engine/tests/CMakeLists.txt (Abi.InTreeConsumer*).
cmake_minimum_required(VERSION 3.28)
project(zeesdr_install_consumer LANGUAGES C CXX)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)  # no C++20 modules (see engine/CMakeLists.txt)

find_package(ZeeSDREngine 0.1.0 CONFIG REQUIRED)

# C11: zse_abi_version() and the zse_fft_ring layout from the C headers alone.
add_executable(zeesdr_consumer_c main.c)
set_target_properties(zeesdr_consumer_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_link_libraries(zeesdr_consumer_c PRIVATE zeesdr::abi)

# C++ (the renderer is C++): the same headers compile without any SDR++ / engine-internal header.
add_executable(zeesdr_consumer_cxx main_cxx.cpp)
set_target_properties(zeesdr_consumer_cxx PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_link_libraries(zeesdr_consumer_cxx PRIVATE zeesdr::abi)
