cmake_minimum_required(VERSION 3.13)
project(recorder)

file(GLOB SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

target_include_directories(recorder PRIVATE "src/")
target_include_directories(recorder PRIVATE "../../decoder_modules/radio/src")# ZeeSDR: SHGetKnownFolderPath (the default recordings folder) and CoTaskMemFree
if (MSVC)
    target_link_libraries(recorder PRIVATE shell32 ole32)
endif ()
# ZeeSDR: test-only hooks are compiled into Debug builds only (Phase 3b security review)
target_compile_definitions(recorder PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)
