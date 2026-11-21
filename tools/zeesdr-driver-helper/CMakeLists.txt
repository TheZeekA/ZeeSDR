# SPDX-License-Identifier: GPL-3.0-or-later
# zeesdr-driver-helper.exe (Phase 1d Task 5): the only elevated code in ZeeSDR. It binds the Microsoft inbox WinUSB
# driver to one RTL-SDR interface-0 instance. Built to bin/ and copied next to ZeeSDR.exe by app/NativeBinaries.targets.
#
# R10: static CRT (/MT), static imports from System32 only (/DEPENDENTLOADFLAG:0x800 = LOAD_LIBRARY_SEARCH_SYSTEM32),
# cfgmgr32.dll and newdev.dll delay-loaded so they load after SetDefaultDllDirectories. DriverHelper.PeImportsSystemOnly
# checks the built PE. R28: helper_logic.cpp is compiled into each target; no /MT library is shared with the tests.

add_executable(zeesdr-driver-helper WIN32
    src/main.cpp src/helper_logic.cpp src/install_winusb.cpp
    zeesdr-driver-helper.manifest)
target_compile_features(zeesdr-driver-helper PRIVATE cxx_std_20)
set_target_properties(zeesdr-driver-helper PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(zeesdr-driver-helper PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(zeesdr-driver-helper PRIVATE /W4 /WX /utf-8 /permissive- /EHsc /guard:cf /sdl)
# cfgmgr32 comes before setupapi: setupapi.lib also exports the CM_* functions, and CM_Locate_DevNodeW must bind to the
# delay-loaded cfgmgr32.dll (main.cpp resolves it with __HrLoadAllImportsForDll before use).
target_link_libraries(zeesdr-driver-helper PRIVATE cfgmgr32 newdev setupapi advapi32 shell32 delayimp)
# CMake merges the .manifest source into the embedded manifest; /MANIFESTUAC:NO because it carries its own trustInfo.
target_link_options(zeesdr-driver-helper PRIVATE
    /DELAYLOAD:cfgmgr32.dll /DELAYLOAD:newdev.dll /DEPENDENTLOADFLAG:0x800
    /MANIFESTUAC:NO /guard:cf /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT)

# ---- tests ----
find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

add_executable(zeesdr_driver_helper_tests tests/test_helper_logic.cpp src/helper_logic.cpp
    ${CMAKE_SOURCE_DIR}/engine/tests/support/no_crash_dialogs.cpp)
target_compile_features(zeesdr_driver_helper_tests PRIVATE cxx_std_20)
target_include_directories(zeesdr_driver_helper_tests PRIVATE src)
target_compile_definitions(zeesdr_driver_helper_tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    ZEESDR_ID_CASES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/tests/id_cases.txt")
target_compile_options(zeesdr_driver_helper_tests PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(zeesdr_driver_helper_tests PRIVATE GTest::gtest GTest::gtest_main shell32)
gtest_discover_tests(zeesdr_driver_helper_tests WORKING_DIRECTORY $<TARGET_FILE_DIR:zeesdr_driver_helper_tests>
    DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 60)

# DriverHelper.PeImportsSystemOnly: dumpbin (next to the MSVC linker) reads the built helper's imports and load config.
get_filename_component(_zeesdr_linker_dir "${CMAKE_LINKER}" DIRECTORY)
find_program(ZEESDR_DUMPBIN dumpbin HINTS "${_zeesdr_linker_dir}" REQUIRED)
add_test(NAME DriverHelper.PeImportsSystemOnly
    COMMAND ${CMAKE_COMMAND} -DDUMPBIN=${ZEESDR_DUMPBIN} -DEXE=$<TARGET_FILE:zeesdr-driver-helper>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_pe_imports.cmake)
set_tests_properties(DriverHelper.PeImportsSystemOnly PROPERTIES TIMEOUT 60)
