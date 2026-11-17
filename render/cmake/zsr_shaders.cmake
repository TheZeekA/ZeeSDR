# SPDX-License-Identifier: GPL-3.0-or-later
# Build-time HLSL compilation with the Windows SDK's fxc.exe. There is no runtime shader compilation:
# zeesdr_render.dll never imports d3dcompiler_47.dll (test Render.NoForbiddenImports).
#
#   zsr_add_shader(<target> FILE <hlsl> ENTRY <entry> PROFILE <vs_5_0|ps_5_0|cs_5_0> VAR <g_name>)
#
# Writes ${CMAKE_CURRENT_BINARY_DIR}/shaders/<g_name>.h (const BYTE <g_name>[], fxc /Fh) and makes <target> (the
# zsr_shaders INTERFACE library, whose include directory is that shaders/ folder) depend on it, so every target that
# links <target> builds after the header exists. The custom command depends on the .hlsl and on common.hlsli next to
# it. Include <windows.h> (for BYTE) before a generated header.
find_program(ZSR_FXC fxc.exe HINTS "$ENV{WindowsSdkVerBinPath}x64" REQUIRED)

function(zsr_add_shader target)
    cmake_parse_arguments(PARSE_ARGV 1 S "" "FILE;ENTRY;PROFILE;VAR" "")
    foreach(k FILE ENTRY PROFILE VAR)
        if(NOT S_${k})
            message(FATAL_ERROR "zsr_add_shader: ${k} is required")
        endif()
    endforeach()
    if(NOT S_PROFILE MATCHES "^(vs|ps|cs)_5_0$")
        message(FATAL_ERROR "zsr_add_shader: PROFILE must be vs_5_0, ps_5_0 or cs_5_0 (got ${S_PROFILE})")
    endif()
    get_filename_component(hlsl "${S_FILE}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(hlsl_dir "${hlsl}" DIRECTORY)
    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    set(out "${out_dir}/${S_VAR}.h")
    file(TO_NATIVE_PATH "${hlsl}" hlsl_native)
    file(TO_NATIVE_PATH "${out}" out_native)
    add_custom_command(
        OUTPUT "${out}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${out_dir}"
        COMMAND "${ZSR_FXC}" /nologo /O3 /WX /Ges /T ${S_PROFILE} /E ${S_ENTRY} /Vn ${S_VAR} /Fh "${out_native}"
                "${hlsl_native}"
        DEPENDS "${hlsl}" "${hlsl_dir}/common.hlsli"
        COMMENT "fxc ${S_PROFILE} ${S_FILE} -> ${S_VAR}.h"
        VERBATIM)
    add_custom_target(${target}_${S_VAR} DEPENDS "${out}")
    add_dependencies(${target} ${target}_${S_VAR})
endfunction()
