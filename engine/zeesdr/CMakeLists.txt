# SPDX-License-Identifier: GPL-3.0-or-later

# ---- zeesdr_support: settings registry, visibleWhen, lint, FFT ring, event bus -------------------
# OBJECT library compiled into zeesdr_core.dll, so there is exactly one copy of each singleton
# (settings(), vfos(), core::*) per process. Only zeesdr_core may link it: engine/CMakeLists.txt fails the
# configure otherwise, and settings/registry.cpp #errors without ZEESDR_BUILDING_CORE.
add_library(zeesdr_support OBJECT
    settings/lint.cpp
    methods/method_registry.cpp
    settings/registry.cpp
    settings/visible_when.cpp
    fft/fft_ring.cpp
    events/event_bus.cpp
    events/log_forwarder.cpp
    tuning/tuner.cpp
    telemetry/telemetry.cpp
    decoders/decoder_output.cpp
    decoders/clean_text.cpp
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
    detect/signal_detector.cpp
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

# ---- zeesdr::abi: the C ABI for in-tree consumers (Phase 1b render/, tests) -----------------------
# Exposes exactly zeesdr/abi/zeesdr_engine.h and zeesdr/fft/fft_ring.h (staged into the build tree, because their
# source include root engine/ also holds engine-internal and SDR++ headers) and links zeesdr_core as
# $<LINK_ONLY:...>: none of zeesdr_core's usage requirements (SDR++ include dirs, Volk/FFTW/zstd headers, C++20,
# /wd4251) propagate, but it is a real target dependency, so $<TARGET_RUNTIME_DLLS:consumer> lists zeesdr_core.dll
# and the vcpkg DLLs it needs (a consumer copies them next to its executable; test Abi.InTreeRuntimeDlls). The
# consumer's link line also gets zeesdr_core's link dependencies (Volk/FFTW/zstd import libs, ws2_32, ...), unused.
# ZSE_FFT_RING_NO_CXX hides fft_ring.h's C++ FftRing class, which needs engine-internal headers.
set(ZEESDR_ABI_HEADERS abi/zeesdr_engine.h fft/fft_ring.h)
set(ZEESDR_ABI_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/abi_include")
foreach(h IN LISTS ZEESDR_ABI_HEADERS)
    configure_file(${h} "${ZEESDR_ABI_INCLUDE_DIR}/zeesdr/${h}" COPYONLY)  # re-copied on change (configure dep)
endforeach()
add_library(zeesdr_abi INTERFACE)
add_library(zeesdr::abi ALIAS zeesdr_abi)
target_include_directories(zeesdr_abi INTERFACE "${ZEESDR_ABI_INCLUDE_DIR}")
target_compile_definitions(zeesdr_abi INTERFACE ZSE_FFT_RING_NO_CXX)
target_link_libraries(zeesdr_abi INTERFACE "$<LINK_ONLY:zeesdr_core>")

# ---- Install (component "engine"): DLL + import lib + its runtime DLLs, the two ABI headers, CMake package ----
# zeesdr_core is not exported (install(EXPORT) would need its PUBLIC vcpkg deps and source-tree include dirs);
# ZeeSDREngineConfig.cmake defines IMPORTED zeesdr::core and INTERFACE zeesdr::abi itself. Consumers:
#   find_package(ZeeSDREngine CONFIG REQUIRED)  ->  target_link_libraries(x PRIVATE zeesdr::abi)
# Stage with `cmake --install <build> --prefix <dir> --component engine`. Upstream's module install rules
# (sdrpp_module.cmake: lib/sdrpp/plugins) are in the default component and not part of the engine stage.
# The MSVC runtime (vcruntime140*.dll, msvcp140*.dll) is not installed.
include(CMakePackageConfigHelpers)
install(FILES "$<TARGET_FILE:zeesdr_core>" "$<TARGET_RUNTIME_DLLS:zeesdr_core>" DESTINATION bin COMPONENT engine)
install(FILES "$<TARGET_PDB_FILE:zeesdr_core>" DESTINATION bin COMPONENT engine OPTIONAL)
install(FILES "$<TARGET_LINKER_FILE:zeesdr_core>" DESTINATION lib COMPONENT engine)
install(FILES abi/zeesdr_engine.h DESTINATION include/zeesdr/abi COMPONENT engine)
install(FILES fft/fft_ring.h DESTINATION include/zeesdr/fft COMPONENT engine)

configure_package_config_file(${PROJECT_SOURCE_DIR}/cmake/ZeeSDREngineConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/ZeeSDREngineConfig.cmake"
    INSTALL_DESTINATION lib/cmake/ZeeSDREngine)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/ZeeSDREngineConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/ZeeSDREngineConfig.cmake"
              "${CMAKE_CURRENT_BINARY_DIR}/ZeeSDREngineConfigVersion.cmake"
        DESTINATION lib/cmake/ZeeSDREngine COMPONENT engine)

add_subdirectory(net)
add_subdirectory(orbit)
