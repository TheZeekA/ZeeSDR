# SPDX-License-Identifier: GPL-3.0-or-later
# Registers a render gtest executable with CTest. Every render gtest executable goes through this function, so
# each test has a TIMEOUT (a hang fails instead of blocking ctest) and links no_crash_dialogs.cpp (a crash in a
# Debug test reports to stderr instead of opening a modal dialog that blocks discovery or ctest).
#
#   zsr_add_gtest(<target> [LABELS <label>...] [TIMEOUT <seconds>=120])
include(GoogleTest)
set(ZSR_NO_CRASH_DIALOGS_SRC "${CMAKE_CURRENT_LIST_DIR}/../tests/support/no_crash_dialogs.cpp")

function(zsr_add_gtest target)
    cmake_parse_arguments(PARSE_ARGV 1 G "" "TIMEOUT" "LABELS")
    if(NOT G_TIMEOUT)
        set(G_TIMEOUT 120)
    endif()
    target_sources(${target} PRIVATE "${ZSR_NO_CRASH_DIALOGS_SRC}")
    set(props TIMEOUT ${G_TIMEOUT})
    if(G_LABELS)
        # One PROPERTIES value: escape the list separators, or each label would be read as a property name.
        string(REPLACE ";" "\\;" labels "${G_LABELS}")
        list(APPEND props LABELS "${labels}")
    endif()
    gtest_discover_tests(${target}
        WORKING_DIRECTORY $<TARGET_FILE_DIR:${target}>
        DISCOVERY_MODE PRE_TEST
        DISCOVERY_TIMEOUT 60
        PROPERTIES ${props})
endfunction()
