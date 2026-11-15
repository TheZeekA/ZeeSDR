# SPDX-License-Identifier: GPL-3.0-or-later
# Minimal build of librtlsdr from the rtl-sdr-blog tree (RTLSDR_SRC). Upstream's CMake is not used:
# it is pkg-config driven and builds tools/static variants we do not want. Library only.
cmake_minimum_required(VERSION 3.20)
project(rtlsdr_blog C)

set(RTLSDR_SRC "" CACHE PATH "rtl-sdr-blog source tree")
include(GNUInstallDirs)
find_package(PThreads4W REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUSB REQUIRED libusb-1.0 IMPORTED_TARGET)

add_library(rtlsdr SHARED
    ${RTLSDR_SRC}/src/librtlsdr.c
    ${RTLSDR_SRC}/src/tuner_e4k.c ${RTLSDR_SRC}/src/tuner_fc0012.c ${RTLSDR_SRC}/src/tuner_fc0013.c
    ${RTLSDR_SRC}/src/tuner_fc2580.c ${RTLSDR_SRC}/src/tuner_r82xx.c)
target_include_directories(rtlsdr PUBLIC
    $<BUILD_INTERFACE:${RTLSDR_SRC}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(rtlsdr PRIVATE PkgConfig::LIBUSB PThreads4W::PThreads4W)
target_compile_definitions(rtlsdr PRIVATE rtlsdr_EXPORTS _CRT_SECURE_NO_WARNINGS _TIMESPEC_DEFINED)
set_target_properties(rtlsdr PROPERTIES OUTPUT_NAME rtlsdr WINDOWS_EXPORT_ALL_SYMBOLS OFF)

install(TARGETS rtlsdr EXPORT rtlsdr-targets
    RUNTIME DESTINATION bin ARCHIVE DESTINATION lib LIBRARY DESTINATION lib)
install(FILES ${RTLSDR_SRC}/include/rtl-sdr.h ${RTLSDR_SRC}/include/rtl-sdr_export.h DESTINATION include)
install(EXPORT rtlsdr-targets FILE rtlsdr-targets.cmake NAMESPACE rtlsdr:: DESTINATION share/rtlsdr)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/rtlsdr-config.cmake
"get_filename_component(_rtlsdr_dir \"\${CMAKE_CURRENT_LIST_FILE}\" PATH)
include(CMakeFindDependencyMacro)
find_dependency(PThreads4W)
include(\"\${_rtlsdr_dir}/rtlsdr-targets.cmake\")
")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/rtlsdr-config.cmake DESTINATION share/rtlsdr)
