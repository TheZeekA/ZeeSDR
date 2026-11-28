# SPDX-License-Identifier: GPL-3.0-or-later
# zeesdr_render: the Direct3D 11 spectrum/waterfall renderer with a C ABI (include/zeesdr_render.h, prefix zsr_).
# Built two ways (Phase 1b plan, P1):
#   - from the repo-root superbuild (CMakeLists.txt at the root), against the in-tree zeesdr::abi target;
#   - standalone (render/CMakePresets.json, render/vcpkg.json), against an installed ZeeSDREngine 0.1 package
#     (CMAKE_PREFIX_PATH=<engine stage>). CI builds this path as the contract test for later consumers.
# zeesdr_render.dll never imports zeesdr_core.dll: it only compiles against the C layout of fft_ring.h through
# $<COMPILE_ONLY:zeesdr::abi> (test Render.NoForbiddenImports).
cmake_minimum_required(VERSION 3.28)
project(zeesdr_render VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++20 modules; stale module dyndep files make ninja assert (see engine/CMakeLists.txt).
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if(PROJECT_IS_TOP_LEVEL)
    # Standalone: the test executables sit next to zeesdr_render.dll and the vcpkg DLLs.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    enable_testing()
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(zsr_shaders)
include(zsr_testing)
include(embed_palettes)

# ---- Engine ABI headers (compile-only) ----------------------------------------------------------------------
if(NOT TARGET zeesdr::abi)
    find_package(ZeeSDREngine 0.1 CONFIG REQUIRED)
endif()
# The include directory and ZSE_FFT_RING_NO_CXX of zeesdr::abi, without linking zeesdr_core.
add_library(zsr_engine_headers INTERFACE)
target_link_libraries(zsr_engine_headers INTERFACE $<COMPILE_ONLY:zeesdr::abi>)

# The waterfall demo needs the engine's module DLLs and zeesdr_test_support, so only the superbuild has it.
if(TARGET zeesdr_test_support)
    set(_zsr_demo_default ON)
else()
    set(_zsr_demo_default OFF)
endif()
option(ZSR_BUILD_DEMO "Build tools/zeesdr-waterfall-demo (superbuild only)" ${_zsr_demo_default})

# ---- Compile settings for render code ----------------------------------------------------------------------
add_library(zsr_compile_options INTERFACE)
target_compile_options(zsr_compile_options INTERFACE
    /W4 /WX /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/permissive- /EHsc>)
target_compile_definitions(zsr_compile_options INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

# ---- Shaders (fxc at build time, embedded as const BYTE g_<name>[] headers) ----------------------------------
add_library(zsr_shaders INTERFACE)
target_include_directories(zsr_shaders INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/shaders")
zsr_add_shader(zsr_shaders FILE shaders/fullscreen_vs.hlsl ENTRY main PROFILE vs_5_0 VAR g_fullscreen_vs)
zsr_add_shader(zsr_shaders FILE shaders/clear_ps.hlsl ENTRY main PROFILE ps_5_0 VAR g_clear_ps)
zsr_add_shader(zsr_shaders FILE shaders/history_ingest_cs.hlsl ENTRY main PROFILE cs_5_0 VAR g_history_ingest_cs)
zsr_add_shader(zsr_shaders FILE shaders/history_pyramid_cs.hlsl ENTRY main PROFILE cs_5_0 VAR g_history_pyramid_cs)
zsr_add_shader(zsr_shaders FILE shaders/waterfall_ps.hlsl ENTRY main PROFILE ps_5_0 VAR g_waterfall_ps)
zsr_add_shader(zsr_shaders FILE shaders/spectrum_accum_cs.hlsl ENTRY main PROFILE cs_5_0 VAR g_spectrum_accum_cs)
zsr_add_shader(zsr_shaders FILE shaders/spectrum_columns_cs.hlsl ENTRY main PROFILE cs_5_0 VAR g_spectrum_columns_cs)
zsr_add_shader(zsr_shaders FILE shaders/persistence_cs.hlsl ENTRY main PROFILE cs_5_0 VAR g_persistence_cs)
zsr_add_shader(zsr_shaders FILE shaders/spectrum_ps.hlsl ENTRY main PROFILE ps_5_0 VAR g_spectrum_ps)
zsr_add_shader(zsr_shaders FILE shaders/blur_ps.hlsl ENTRY down PROFILE ps_5_0 VAR g_blur_down_ps)
zsr_add_shader(zsr_shaders FILE shaders/blur_ps.hlsl ENTRY downBright PROFILE ps_5_0 VAR g_blur_down_bright_ps)
zsr_add_shader(zsr_shaders FILE shaders/blur_ps.hlsl ENTRY up PROFILE ps_5_0 VAR g_blur_up_ps)
zsr_add_shader(zsr_shaders FILE shaders/composite_ps.hlsl ENTRY main PROFILE ps_5_0 VAR g_composite_ps)

# ---- zsr_core: pure C++ (no D3D) -- view maths, motion, clock, and later layout/ticks/levels/palettes/interaction ----
add_library(zsr_core STATIC src/core/view.cpp src/core/motion.cpp src/core/clock.cpp
    src/core/layout.cpp src/core/passband.cpp src/core/format.cpp
    src/core/json_guard.cpp src/core/palette.cpp src/core/auto_levels.cpp
    src/core/ring_reader.cpp src/core/host_data.cpp src/core/interaction.cpp)
# interaction.h uses the C types of the public header (zsr_pointer_event, the request and cursor enums).
target_include_directories(zsr_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/include")
# builtin_palettes.inc (embed_palettes.cmake) is included by palette.cpp only.
target_include_directories(zsr_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
find_package(nlohmann_json CONFIG REQUIRED)
target_link_libraries(zsr_core PUBLIC zsr_compile_options zsr_engine_headers PRIVATE nlohmann_json::nlohmann_json)

# ---- zsr_gpu: D3D11 / D2D / DirectWrite / WIC -- device, targets, renderer, PNG -----------------------------------
add_library(zsr_gpu STATIC src/gpu/device.cpp src/gpu/target.cpp src/gpu/png_wic.cpp src/gpu/renderer.cpp
    src/gpu/history.cpp src/gpu/waterfall_pass.cpp src/gpu/spectrum_pass.cpp src/gpu/post_pass.cpp
    src/gpu/text_layer.cpp src/gpu/snapshot.cpp src/gpu/gpu_timer.cpp)
target_include_directories(zsr_gpu PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# Only the allowed Windows SDK libraries (Global Constraints); no d3dcompiler.
target_link_libraries(zsr_gpu PUBLIC zsr_core zsr_shaders zsr_compile_options
    d3d11 dxgi d2d1 dwrite windowscodecs ole32 dwmapi user32 avrt)

# ---- zsr_abi_static: render_abi.cpp without dllexport, for zsr_gpu_tests (ABI + internal seams together) ---------
add_library(zsr_abi_static STATIC src/abi/render_abi.cpp)
target_compile_definitions(zsr_abi_static PUBLIC ZSR_STATIC)
target_link_libraries(zsr_abi_static PUBLIC zsr_gpu PRIVATE zsr_engine_headers)

# ---- zeesdr_render.dll -----------------------------------------------------------------------------------------
add_library(zeesdr_render SHARED src/abi/render_abi.cpp)
target_include_directories(zeesdr_render PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_definitions(zeesdr_render PRIVATE ZEESDR_BUILDING_RENDER)
target_link_libraries(zeesdr_render PRIVATE zsr_compile_options zsr_engine_headers zsr_gpu)

if(ZSR_BUILD_DEMO AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../tools/zeesdr-waterfall-demo/CMakeLists.txt")
    add_subdirectory(../tools/zeesdr-waterfall-demo ${CMAKE_CURRENT_BINARY_DIR}/tools/zeesdr-waterfall-demo)
endif()

add_subdirectory(tests)
