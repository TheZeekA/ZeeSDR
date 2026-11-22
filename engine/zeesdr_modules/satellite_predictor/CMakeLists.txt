# SPDX-License-Identifier: GPL-3.0-or-later
# ZeeSDR's own module (not from SDR++): engine/zeesdr_modules/ is never synced from upstream (docs/upstream-sync.md).
cmake_minimum_required(VERSION 3.13)
project(satellite_predictor)

file(GLOB_RECURSE SRC CONFIGURE_DEPENDS "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

target_include_directories(satellite_predictor PRIVATE "src/")
target_link_libraries(satellite_predictor PRIVATE zeesdr_orbit)
# The test hooks ("_test" method) exist only in Debug builds
target_compile_definitions(satellite_predictor PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)
