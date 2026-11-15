# SPDX-License-Identifier: GPL-3.0-or-later
add_library(zeesdr_support STATIC
    settings/lint.cpp
    settings/registry.cpp
    settings/visible_when.cpp
)
target_include_directories(zeesdr_support PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdrpp/core/src
)
target_compile_features(zeesdr_support PUBLIC cxx_std_20)
