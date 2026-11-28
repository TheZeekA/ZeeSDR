# SPDX-License-Identifier: GPL-3.0-or-later
# ZeeSDR superbuild (Phase 1b plan, P1): the primary build. It adds engine/ and then render/, so render/ uses the
# in-tree zeesdr::abi target (no install step; engine edits are picked up directly), the waterfall demo can use the
# engine's module DLLs and zeesdr_test_support, and one ctest run covers engine and renderer.
#   cmake --preset all-x64-debug && cmake --build build/all-x64-debug && ctest --test-dir build/all-x64-debug
# vcpkg reads engine/vcpkg.json (VCPKG_MANIFEST_DIR in CMakePresets.json), which therefore also lists the renderer's
# nlohmann-json (P2). render/ still configures standalone against an installed ZeeSDREngine 0.1 package with its own
# manifest (render/CMakePresets.json); CI builds both paths.
cmake_minimum_required(VERSION 3.28)
project(zeesdr VERSION 0.2.0 LANGUAGES C CXX)

# One output dir: zeesdr_core.dll, zeesdr_render.dll, the vcpkg DLLs and every test executable sit together.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
# No C++20 modules are used; stale module dyndep files make ninja assert (see engine/CMakeLists.txt).
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # scripts/check-no-imgui.ps1 reads compile_commands.json

enable_testing()
add_subdirectory(engine)
add_subdirectory(render)
# Phase 1d Task 5: the elevated WinUSB driver helper (static CRT, System32-only imports) and its tests.
add_subdirectory(tools/zeesdr-driver-helper)
