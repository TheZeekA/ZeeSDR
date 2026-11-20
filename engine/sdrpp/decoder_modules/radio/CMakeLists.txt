cmake_minimum_required(VERSION 3.13)
project(radio)

file(GLOB_RECURSE SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

target_include_directories(radio PRIVATE "src/")
# ZeeSDR: the test hook ("_test" method, env ZEESDR_RADIO_TEST_HOOKS) exists only in Debug builds
target_compile_definitions(radio PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)