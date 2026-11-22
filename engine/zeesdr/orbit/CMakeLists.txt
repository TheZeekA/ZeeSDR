# SPDX-License-Identifier: GPL-3.0-or-later
# zeesdr_orbit (Phase 4c): TLE parser, SGP4/SDP4, frames, look angles, Doppler and the pass finder. Pure maths: no network,
# no files, no threads, no clock (time is always a parameter). A STATIC library with no dependencies and no singletons,
# linked into the Satellite Predictor module and the tests; not part of zeesdr_core.
add_library(zeesdr_orbit STATIC time.cpp tle.cpp sgp4.cpp frames.cpp passes.cpp)
target_include_directories(zeesdr_orbit PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_compile_features(zeesdr_orbit PUBLIC cxx_std_20)
set_target_properties(zeesdr_orbit PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(zeesdr_orbit PRIVATE /utf-8)
endif()
