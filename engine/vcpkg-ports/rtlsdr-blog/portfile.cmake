# SPDX-License-Identifier: GPL-3.0-or-later
vcpkg_check_linkage(ONLY_DYNAMIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO rtlsdrblog/rtl-sdr-blog
    REF V${VERSION}
    SHA512 fa3898e323e61ec2dae9a331848d02f5e3e75c99b0da3e918b914e90570efecb1dab94576c9b89651a98014e7f34acc2bbf42f05c665ccc38064649f8036edf9
    HEAD_REF master
)

vcpkg_find_acquire_program(PKGCONFIG)

vcpkg_cmake_configure(
    SOURCE_PATH "${CMAKE_CURRENT_LIST_DIR}"
    OPTIONS
        "-DRTLSDR_SRC=${SOURCE_PATH}"
        "-DPKG_CONFIG_EXECUTABLE=${PKGCONFIG}"
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH share/rtlsdr PACKAGE_NAME rtlsdr)
vcpkg_copy_pdbs()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYING")
