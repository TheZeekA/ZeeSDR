# SPDX-License-Identifier: GPL-3.0-or-later
# Demo.SelfTestKeepsForeignFiles: --self-test must delete only the engine's own config files in --config (config.json,
# config.json.*, *.corrupt-*), never a directory or any other file.
#   cmake -DDEMO=<exe> -DMODULES=<dir> -DDIR=<scratch dir> -P demo_keep_files.cmake
foreach(v DEMO MODULES DIR)
    if(NOT DEFINED ${v} OR "${${v}}" STREQUAL "")
        message(FATAL_ERROR "${v} is not set")
    endif()
endforeach()

file(REMOVE_RECURSE "${DIR}")
file(MAKE_DIRECTORY "${DIR}/subdir")
file(WRITE "${DIR}/unrelated.txt" "keep me")
file(WRITE "${DIR}/subdir/inner.txt" "keep me too")
# A saved VFO offset in a stale config.json: if the file survived, the engine would restore Radio at -300 kHz and the
# self-test would report "Radio at -300000 Hz" instead of 0 Hz.
file(WRITE "${DIR}/config.json" "{\"vfoOffsets\": {\"Radio\": -300000.0}}")
file(WRITE "${DIR}/config.json.tmp" "stale")
file(WRITE "${DIR}/config.json.corrupt-20200101-000000" "stale")

execute_process(
    COMMAND "${DEMO}" --synth --offscreen --adapter warp --self-test 60 --config "${DIR}" --modules "${MODULES}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 110)
message("${out}")
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "the self-test failed (${rc}):\n${err}")
endif()

set(problems "")
foreach(f unrelated.txt subdir subdir/inner.txt)
    if(NOT EXISTS "${DIR}/${f}")
        string(APPEND problems "\n  ${f} was deleted")
    endif()
endforeach()
foreach(f config.json.tmp config.json.corrupt-20200101-000000)
    if(EXISTS "${DIR}/${f}")
        string(APPEND problems "\n  ${f} survived")
    endif()
endforeach()
if(NOT out MATCHES "Radio at 0 Hz")
    string(APPEND problems "\n  the stale config.json was not deleted before zse_init (no \"Radio at 0 Hz\")")
endif()
file(REMOVE_RECURSE "${DIR}")
if(problems)
    message(FATAL_ERROR "the self-test touched the wrong files:${problems}")
endif()
