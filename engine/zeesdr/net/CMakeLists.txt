# SPDX-License-Identifier: GPL-3.0-or-later
# zeesdr_net (Phase 3b): the bounded listener and the localhost-first policy. A STATIC library linked into each network
# module (and tests); not part of zeesdr_core: it holds no singletons. Debug builds define ZEESDR_TESTING, which lets
# the tests replace the "other computers" bind address with a loopback one (ruling B4).
add_library(zeesdr_net STATIC policy.cpp listener.cpp udp_sender.cpp resolve.cpp pump.cpp)
target_include_directories(zeesdr_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_compile_features(zeesdr_net PUBLIC cxx_std_20)
target_compile_definitions(zeesdr_net PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)
target_link_libraries(zeesdr_net PUBLIC ws2_32)
set_target_properties(zeesdr_net PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(zeesdr_net PRIVATE /utf-8)
endif()
