cmake_minimum_required(VERSION 3.13)
project(vor_receiver)

file(GLOB_RECURSE SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

target_include_directories(vor_receiver PRIVATE "src/")
# ZeeSDR: the test hook ("_test" method) exists only in Debug builds
target_compile_definitions(vor_receiver PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)
