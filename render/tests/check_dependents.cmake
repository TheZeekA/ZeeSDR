# SPDX-License-Identifier: GPL-3.0-or-later
# CTest Render.NoForbiddenImports: zeesdr_render.dll must not import zeesdr_core.dll (it reads only the C layout of
# fft_ring.h, through $<COMPILE_ONLY:zeesdr::abi>) nor d3dcompiler_*.dll (shaders are compiled at build time by fxc).
# Inputs (-D): DLL (the zeesdr_render.dll path), DUMPBIN (dumpbin.exe, found at configure time).
if(NOT DEFINED DUMPBIN OR "${DUMPBIN}" STREQUAL "" OR DUMPBIN MATCHES "-NOTFOUND$" OR NOT EXISTS "${DUMPBIN}")
    message(FATAL_ERROR "check_dependents: dumpbin not found (DUMPBIN='${DUMPBIN}'); configure from a VS dev shell")
endif()
if(NOT DEFINED DLL OR NOT EXISTS "${DLL}")
    message(FATAL_ERROR "check_dependents: DLL '${DLL}' does not exist")
endif()

file(TO_NATIVE_PATH "${DLL}" dll_native)
execute_process(COMMAND "${DUMPBIN}" /nologo /dependents "${dll_native}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
message(STATUS "dumpbin /dependents exit ${rc}\n${out}${err}")
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "check_dependents: dumpbin failed (exit ${rc})")
endif()

# CMake regexes have no case-insensitive flag; dumpbin prints DLL names in their import-table case.
string(TOLOWER "${out}" lower)
if(NOT lower MATCHES "image has the following dependencies")
    message(FATAL_ERROR "check_dependents: unexpected dumpbin output (no dependency list)")
endif()
if(lower MATCHES "zeesdr_core\\.dll")
    message(FATAL_ERROR "check_dependents: zeesdr_render.dll imports zeesdr_core.dll")
endif()
if(lower MATCHES "d3dcompiler")
    message(FATAL_ERROR "check_dependents: zeesdr_render.dll imports d3dcompiler (runtime shader compilation)")
endif()
message(STATUS "check_dependents: OK")
