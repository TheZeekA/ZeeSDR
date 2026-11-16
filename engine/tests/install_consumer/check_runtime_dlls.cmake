# SPDX-License-Identifier: GPL-3.0-or-later
# Abi.InTreeRuntimeDlls: $<TARGET_RUNTIME_DLLS:consumer> of an in-tree zeesdr::abi consumer (passed as DLLS, entries
# separated by '|') must list zeesdr_core.dll and the vcpkg DLLs it needs, so a consumer such as the Phase 1b
# renderer can copy them next to its executable.
string(REPLACE "|" ";" dlls "${DLLS}")
set(names "")
foreach(d IN LISTS dlls)
    get_filename_component(n "${d}" NAME)
    string(TOLOWER "${n}" n)
    list(APPEND names "${n}")
endforeach()
foreach(want zeesdr_core.dll volk.dll fftw3f.dll zstd.dll)
    if(NOT want IN_LIST names)
        message(FATAL_ERROR "${want} missing from TARGET_RUNTIME_DLLS: ${DLLS}")
    endif()
endforeach()
message(STATUS "runtime DLLs: ${names}")
