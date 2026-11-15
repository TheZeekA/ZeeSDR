# SPDX-License-Identifier: GPL-3.0-or-later

# ---- zeesdr_support: settings registry, visibleWhen, lint, FFT ring, event bus -------------------
# OBJECT library compiled into zeesdr_core.dll, so there is exactly one copy of each singleton
# (settings(), vfos(), core::*) per process. Only zeesdr_core may link it: engine/CMakeLists.txt fails the
# configure otherwise, and settings/registry.cpp #errors without ZEESDR_BUILDING_CORE.
add_library(zeesdr_support OBJECT
    settings/lint.cpp
    settings/registry.cpp
    settings/visible_when.cpp
    fft/fft_ring.cpp
    events/event_bus.cpp
    events/log_forwarder.cpp
    tuning/tuner.cpp
    telemetry/telemetry.cpp
)
target_include_directories(zeesdr_support PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${SDRPP_CORE_ROOT}
)
target_compile_features(zeesdr_support PUBLIC cxx_std_20)
target_compile_definitions(zeesdr_support PRIVATE ZEESDR_BUILDING_CORE)

# ---- zeesdr_core: SDR++ core without GUI ----------------------------------------------------------
# Defined here instead of in engine/sdrpp/core/CMakeLists.txt so the upstream file stays untouched.
# Excluded from upstream core/src: gui/**, imgui/** (ImGui/GLFW/OpenGL), core.cpp (sdrpp_main, GUI
# startup; its globals live in core_globals.cpp, its config logic in engine.cpp) and server.cpp
# (SmGui-based server mode; returns in Phase 3). backends/** is never added.
file(GLOB_RECURSE SDRPP_CORE_SRC CONFIGURE_DEPENDS "${SDRPP_CORE_ROOT}/*.cpp" "${SDRPP_CORE_ROOT}/*.c")
list(FILTER SDRPP_CORE_SRC EXCLUDE REGEX "/core/src/(gui|imgui)/")
list(FILTER SDRPP_CORE_SRC EXCLUDE REGEX "/core/src/(core|server)\\.cpp$")

add_library(zeesdr_core SHARED
    ${SDRPP_CORE_SRC}
    core_globals.cpp
    core_settings.cpp
    engine.cpp
    engine_vfo.cpp
    view/vfo_registry.cpp
    abi/engine_abi.cpp
)
add_library(sdrpp_core ALIAS zeesdr_core)  # module CMake (sdrpp_module.cmake) links sdrpp_core
target_link_libraries(zeesdr_core PRIVATE zeesdr_support)

target_include_directories(zeesdr_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${SDRPP_CORE_ROOT}
)
# SDRPP_IS_CORE: upstream SDRPP_EXPORT globals are dllexport inside the core.
target_compile_definitions(zeesdr_core PRIVATE SDRPP_IS_CORE ZEESDR_BUILDING_CORE FLOG_ANDROID_TAG="SDR++")
target_compile_features(zeesdr_core PUBLIC cxx_std_20)
set_target_properties(zeesdr_core PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
if(MSVC)
    # /utf-8: upstream sources contain UTF-8 literals. C4251: std members of exported classes.
    target_compile_options(zeesdr_core PRIVATE /utf-8 /bigobj)
    target_compile_options(zeesdr_core PUBLIC /wd4251)
    target_compile_options(zeesdr_support PRIVATE /utf-8 /bigobj /wd4251)
endif()

target_link_libraries(zeesdr_core PUBLIC
    Volk::volk
    FFTW3::fftw3f
    zstd::libzstd_shared
)
if(WIN32)
    target_link_libraries(zeesdr_core PUBLIC wsock32 ws2_32 iphlpapi)
endif()
