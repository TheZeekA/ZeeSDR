# SPDX-License-Identifier: GPL-3.0-or-later
# Overlay port: gnuradio/volk (SIMD kernels used by SDR++). vcpkg's own "volk" is the Vulkan loader.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO gnuradio/volk
    REF v${VERSION}
    SHA512 65d34d3eccbaf0f4c887b2127875e9a16216bce18e2e3d71cfaefa956a6b73a95872a251ea01cd61e6b6b5378f6be544203bad2575d074e6f51bcf74718ce8d6
    HEAD_REF main
)

# Kernels are generated from Mako templates at build time.
x_vcpkg_get_python_packages(
    PYTHON_VERSION 3
    PACKAGES mako==1.3.5 MarkupSafe==3.0.2
    OUT_PYTHON_VAR PYTHON3
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        "-DPYTHON_EXECUTABLE=${PYTHON3}"
        -DVOLK_CPU_FEATURES=ON
        -DENABLE_TESTING=OFF
        -DENABLE_MODTOOL=OFF
        -DENABLE_STATIC_LIBS=OFF
        -DENABLE_ORC=OFF
        -DENABLE_PROFILING=OFF
        -DCMAKE_DISABLE_FIND_PACKAGE_Git=ON
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/volk PACKAGE_NAME Volk)
vcpkg_copy_pdbs()
vcpkg_fixup_pkgconfig()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYING")
