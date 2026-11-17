# SPDX-License-Identifier: GPL-3.0-or-later
# zeesdr-waterfall-demo: a Win32 host that wires the engine (zse_*, zeesdr_core.dll) to the renderer (zsr_*,
# zeesdr_render.dll) in a real window, so the owner can see the waterfall before the shell exists (Phase 1b Task 15).
# Superbuild only (render/CMakeLists.txt adds this directory when ZSR_BUILD_DEMO is ON): it needs the engine's module
# DLLs and zeesdr_test_support (the synthetic IQ file of --synth).
# A console-subsystem executable on purpose: --stats and --self-test print to stdout/stderr, which ctest captures.
add_executable(zeesdr-waterfall-demo
    main.cpp
    engine_bridge.cpp
    crash_report.cpp
    no_audio_seam.cpp
    demo.manifest
    # The same no-crash-dialog handlers as the tests: a crash on CI exits instead of opening a WER dialog (R32).
    ${CMAKE_CURRENT_SOURCE_DIR}/../../render/tests/support/no_crash_dialogs.cpp)
target_link_libraries(zeesdr-waterfall-demo PRIVATE
    zeesdr::abi zeesdr_render zeesdr_test_support zsr_compile_options nlohmann_json::nlohmann_json user32 shell32 dbghelp)
# demo.manifest (PerMonitorV2 DPI awareness, UTF-8 active code page) is merged with the linker's manifest and embedded
# by CMake's MSVC .manifest source handling.

# Everything the exe needs next to it: the runtime DLLs (zeesdr_core, zeesdr_render, the vcpkg DLLs) and data/
# (the sample band plan and bookmarks, the demo's defaults). The exe already lands in bin/, where most of them live;
# copy_if_different makes that a no-op there and keeps the demo runnable if its output directory ever moves.
add_custom_command(TARGET zeesdr-waterfall-demo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_RUNTIME_DLLS:zeesdr-waterfall-demo> $<TARGET_FILE:zeesdr_render> $<TARGET_FILE_DIR:zeesdr-waterfall-demo>
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/data $<TARGET_FILE_DIR:zeesdr-waterfall-demo>/data
    COMMAND_EXPAND_LISTS
    COMMENT "Copying the waterfall demo's runtime DLLs and data/")
