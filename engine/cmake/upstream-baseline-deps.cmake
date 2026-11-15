# SPDX-License-Identifier: GPL-3.0-or-later
# Used only for the unmodified-upstream baseline build (CMAKE_PROJECT_INCLUDE).
# Upstream's Windows CMake hardcodes C:/Program Files/PothosSDR and
# C:/Program Files (x86)/RtAudio paths. Instead of editing engine/sdrpp/, we
# pre-define the global targets it links by bare name (volk, rtlsdr, rtaudio).
# ZEESDR_POTHOS_ROOT: PothosSDR tree providing volk + librtlsdr (volk is not in vcpkg).
if(NOT ZEESDR_POTHOS_ROOT)
    message(FATAL_ERROR "Set -DZEESDR_POTHOS_ROOT=<PothosSDR install/extract dir>")
endif()

if(NOT TARGET volk)
    add_library(volk SHARED IMPORTED GLOBAL)
    set_target_properties(volk PROPERTIES
        IMPORTED_IMPLIB "${ZEESDR_POTHOS_ROOT}/lib/volk.lib"
        IMPORTED_LOCATION "${ZEESDR_POTHOS_ROOT}/bin/volk.dll"
        INTERFACE_INCLUDE_DIRECTORIES "${ZEESDR_POTHOS_ROOT}/include")
endif()
if(NOT TARGET rtlsdr)
    add_library(rtlsdr SHARED IMPORTED GLOBAL)
    set_target_properties(rtlsdr PROPERTIES
        IMPORTED_IMPLIB "${ZEESDR_POTHOS_ROOT}/lib/rtlsdr.lib"
        IMPORTED_LOCATION "${ZEESDR_POTHOS_ROOT}/bin/rtlsdr.dll"
        INTERFACE_INCLUDE_DIRECTORIES "${ZEESDR_POTHOS_ROOT}/include")
endif()
if(NOT TARGET rtaudio)
    find_package(RtAudio CONFIG REQUIRED)
    add_library(rtaudio INTERFACE IMPORTED GLOBAL)
    target_link_libraries(rtaudio INTERFACE RtAudio::rtaudio)
    if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
        target_include_directories(rtaudio INTERFACE
            "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include/rtaudio")
    endif()
endif()
