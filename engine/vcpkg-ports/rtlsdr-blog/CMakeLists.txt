# SPDX-License-Identifier: GPL-3.0-or-later
# Minimal build of librtlsdr from the rtl-sdr-blog tree (RTLSDR_SRC). Upstream's CMake is not used:
# it is pkg-config driven and builds tools/static variants we do not want. Library only.
cmake_minimum_required(VERSION 3.20)
project(rtlsdr_blog C)

set(RTLSDR_SRC "" CACHE PATH "rtl-sdr-blog source tree")
include(GNUInstallDirs)
find_package(PThreads4W REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUSB REQUIRED libusb-1.0)

# libusb as a SHARED IMPORTED target (vcpkg's libusb has pkg-config only, whose IMPORTED_TARGET is INTERFACE and is
# not recorded in the export). Both private link dependencies of rtlsdr.dll are then recorded in rtlsdr-targets.cmake
# as IMPORTED_LINK_DEPENDENT_LIBRARIES, so a consumer's $<TARGET_RUNTIME_DLLS> includes pthreadVC3.dll and
# libusb-1.0.dll. rtlsdr-config.cmake therefore defines both targets: find_dependency(PThreads4W) and rtlsdr::libusb.
find_library(LIBUSB_IMPLIB NAMES libusb-1.0 usb-1.0 HINTS ${LIBUSB_LIBDIR} ${LIBUSB_LIBRARY_DIRS} NO_DEFAULT_PATH REQUIRED)
get_filename_component(_libusb_libdir "${LIBUSB_IMPLIB}" DIRECTORY)
find_file(LIBUSB_DLL NAMES libusb-1.0.dll HINTS "${_libusb_libdir}/../bin" NO_DEFAULT_PATH REQUIRED)
add_library(rtlsdr::libusb SHARED IMPORTED)
set_target_properties(rtlsdr::libusb PROPERTIES
    IMPORTED_IMPLIB "${LIBUSB_IMPLIB}" IMPORTED_LOCATION "${LIBUSB_DLL}"
    INTERFACE_INCLUDE_DIRECTORIES "${LIBUSB_INCLUDE_DIRS}")

add_library(rtlsdr SHARED
    ${RTLSDR_SRC}/src/librtlsdr.c
    ${RTLSDR_SRC}/src/tuner_e4k.c ${RTLSDR_SRC}/src/tuner_fc0012.c ${RTLSDR_SRC}/src/tuner_fc0013.c
    ${RTLSDR_SRC}/src/tuner_fc2580.c ${RTLSDR_SRC}/src/tuner_r82xx.c)
target_include_directories(rtlsdr PUBLIC
    $<BUILD_INTERFACE:${RTLSDR_SRC}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(rtlsdr PRIVATE rtlsdr::libusb PThreads4W::PThreads4W)
target_compile_definitions(rtlsdr PRIVATE rtlsdr_EXPORTS _CRT_SECURE_NO_WARNINGS _TIMESPEC_DEFINED)
set_target_properties(rtlsdr PROPERTIES OUTPUT_NAME rtlsdr WINDOWS_EXPORT_ALL_SYMBOLS OFF)

install(TARGETS rtlsdr EXPORT rtlsdr-targets
    RUNTIME DESTINATION bin ARCHIVE DESTINATION lib LIBRARY DESTINATION lib)
install(FILES ${RTLSDR_SRC}/include/rtl-sdr.h ${RTLSDR_SRC}/include/rtl-sdr_export.h DESTINATION include)
install(EXPORT rtlsdr-targets FILE rtlsdr-targets.cmake NAMESPACE rtlsdr:: DESTINATION share/rtlsdr)
# rtlsdr::libusb points into the vcpkg installed tree next to this package (share/rtlsdr -> ../../{,debug/}...).
# Only the configurations whose files exist are added (VCPKG_BUILD_TYPE=release has no debug tree).
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/rtlsdr-config.cmake
"get_filename_component(_rtlsdr_dir \"\${CMAKE_CURRENT_LIST_FILE}\" PATH)
get_filename_component(_rtlsdr_prefix \"\${_rtlsdr_dir}/../..\" ABSOLUTE)
include(CMakeFindDependencyMacro)
find_dependency(PThreads4W)
if(NOT TARGET rtlsdr::libusb)
    add_library(rtlsdr::libusb SHARED IMPORTED)
    set_target_properties(rtlsdr::libusb PROPERTIES INTERFACE_INCLUDE_DIRECTORIES \"\${_rtlsdr_prefix}/include/libusb-1.0\")
    foreach(_rtlsdr_cfg IN ITEMS RELEASE DEBUG)
        if(_rtlsdr_cfg STREQUAL \"DEBUG\")
            set(_rtlsdr_root \"\${_rtlsdr_prefix}/debug\")
        else()
            set(_rtlsdr_root \"\${_rtlsdr_prefix}\")
        endif()
        if(EXISTS \"\${_rtlsdr_root}/bin/libusb-1.0.dll\")
            set_property(TARGET rtlsdr::libusb APPEND PROPERTY IMPORTED_CONFIGURATIONS \${_rtlsdr_cfg})
            set_target_properties(rtlsdr::libusb PROPERTIES
                IMPORTED_IMPLIB_\${_rtlsdr_cfg} \"\${_rtlsdr_root}/lib/libusb-1.0.lib\"
                IMPORTED_LOCATION_\${_rtlsdr_cfg} \"\${_rtlsdr_root}/bin/libusb-1.0.dll\")
        endif()
    endforeach()
    unset(_rtlsdr_cfg)
    unset(_rtlsdr_root)
endif()
include(\"\${_rtlsdr_dir}/rtlsdr-targets.cmake\")
unset(_rtlsdr_prefix)
")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/rtlsdr-config.cmake DESTINATION share/rtlsdr)
