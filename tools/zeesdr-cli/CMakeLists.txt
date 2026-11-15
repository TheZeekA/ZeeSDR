# SPDX-License-Identifier: GPL-3.0-or-later
# Console harness that drives the engine through the C ABI only (zeesdr_engine.h). Output lands in bin/ next to
# zeesdr_core.dll and the vcpkg DLLs.
add_executable(zeesdr-cli main.cpp)
target_link_libraries(zeesdr-cli PRIVATE zeesdr_core)
target_compile_features(zeesdr-cli PRIVATE cxx_std_20)
if(MSVC)
    target_compile_options(zeesdr-cli PRIVATE /utf-8 /W4)
endif()
