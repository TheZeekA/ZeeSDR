cmake_minimum_required(VERSION 3.13)
project(scanner)

file(GLOB SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

target_include_directories(scanner PRIVATE "src/")
# ZeeSDR: test-only hooks are compiled into Debug builds only (Phase 3b security review)
target_compile_definitions(scanner PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)
