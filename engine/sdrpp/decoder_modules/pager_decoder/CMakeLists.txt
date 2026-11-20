cmake_minimum_required(VERSION 3.13)
project(pager_decoder)

# ZeeSDR (Phase 4a): POCSAG only. FLEX is an upstream stub (src/flex/*, kept but not built); it returns in 4b if
# written from the specification.
set(SRC src/main.cpp src/pocsag/pocsag.cpp)

include(${SDRPP_MODULE_CMAKE})

target_include_directories(pager_decoder PRIVATE "src/")
# ZeeSDR: the test hook ("_test" method) exists only in Debug builds
target_compile_definitions(pager_decoder PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)
