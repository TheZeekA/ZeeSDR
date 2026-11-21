# SPDX-License-Identifier: GPL-3.0-or-later
# CTest Install.ConsumerBuilds: installs the engine build into <build>/stage, then configures, builds and runs the
# install_consumer project against that stage with the outer build's generator, compilers and build type. Any
# non-zero step fails the test. The consumers run with PATH = <stage>/bin + Windows system dirs only, so the stage
# must carry zeesdr_core.dll's runtime dependencies itself.
#
# Inputs (-D): BUILD_DIR, CONSUMER_SRC, GENERATOR, BUILD_TYPE, C_COMPILER, CXX_COMPILER, MAKE_PROGRAM (optional)
foreach(v BUILD_DIR CONSUMER_SRC GENERATOR BUILD_TYPE C_COMPILER CXX_COMPILER)
    if(NOT DEFINED ${v} OR "${${v}}" STREQUAL "")
        message(FATAL_ERROR "run.cmake: ${v} not set")
    endif()
endforeach()

# Started from a plain shell (no developer environment): use the toolchain environment the build was configured in
if("$ENV{INCLUDE}" STREQUAL "" AND DEFINED TOOL_ENV AND EXISTS "${TOOL_ENV}")
    include("${TOOL_ENV}")
endif()

set(stage "${BUILD_DIR}/stage")
set(cbuild "${BUILD_DIR}/install_consumer")

function(run_step what)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    message(STATUS "[${what}] exit ${rc}\n${out}${err}")
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "${what} failed (exit ${rc})")
    endif()
    set(step_out "${out}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${stage}" "${cbuild}")
run_step(install "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${stage}" --config "${BUILD_TYPE}"
         --component engine)

set(cfg_args -S "${CONSUMER_SRC}" -B "${cbuild}" -G "${GENERATOR}"
    "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}" "-DCMAKE_C_COMPILER=${C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    "-DCMAKE_PREFIX_PATH=${stage}" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF)
if(MAKE_PROGRAM)
    list(APPEND cfg_args "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}")
endif()
run_step(configure "${CMAKE_COMMAND}" ${cfg_args})
run_step(build "${CMAKE_COMMAND}" --build "${cbuild}" --config "${BUILD_TYPE}")

# Only the stage and the OS on PATH: proves the stage is self-contained (the build's bin/ is not used).
file(TO_NATIVE_PATH "${stage}/bin" stage_bin)
set(ENV{PATH} "${stage_bin};$ENV{SystemRoot}/System32;$ENV{SystemRoot}")
foreach(exe zeesdr_consumer_c zeesdr_consumer_cxx)
    file(GLOB_RECURSE found "${cbuild}/${exe}.exe")
    list(LENGTH found n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "expected one ${exe}.exe under ${cbuild}, found: ${found}")
    endif()
    run_step(${exe} "${found}")
    string(STRIP "${step_out}" printed)
    if(NOT printed STREQUAL "3")
        message(FATAL_ERROR "${exe} printed '${printed}', expected '3'")
    endif()
endforeach()
message(STATUS "Install.ConsumerBuilds: OK")
