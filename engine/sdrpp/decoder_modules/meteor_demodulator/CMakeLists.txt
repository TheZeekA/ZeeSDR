cmake_minimum_required(VERSION 3.13)
project(meteor_demodulator)

file(GLOB_RECURSE SRC "src/*.cpp" "src/*.c")

include(${SDRPP_MODULE_CMAKE})

target_include_directories(meteor_demodulator PRIVATE "src/")
# ZeeSDR (Phase 4b): the test hook ("_test" method) exists only in Debug builds
target_compile_definitions(meteor_demodulator PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)
