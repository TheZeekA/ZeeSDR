# THROWAWAY spike (Task 14). Not part of engine/ build or CI.
cmake_minimum_required(VERSION 3.25)
project(spike_render CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_library(spike_render SHARED spike_render.cpp)
target_compile_definitions(spike_render PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(spike_render PRIVATE /W4 /permissive- /EHsc)
target_link_libraries(spike_render PRIVATE d3d11 dxgi d3dcompiler dwmapi windowscodecs ole32)
