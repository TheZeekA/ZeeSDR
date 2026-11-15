cmake_minimum_required(VERSION 3.13)
project(audio_sink)

file(GLOB SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

# ZeeSDR: RtAudio from vcpkg (upstream hardcoded "C:/Program Files (x86)/RtAudio" and pkg-config paths)
find_package(RtAudio CONFIG REQUIRED)
target_link_libraries(audio_sink PRIVATE RtAudio::rtaudio)
