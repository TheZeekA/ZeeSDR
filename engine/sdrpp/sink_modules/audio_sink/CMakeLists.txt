cmake_minimum_required(VERSION 3.13)
project(audio_sink)

file(GLOB SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

# ZeeSDR: RtAudio from vcpkg (upstream hardcoded "C:/Program Files (x86)/RtAudio" and pkg-config paths)
find_package(RtAudio CONFIG REQUIRED)
target_link_libraries(audio_sink PRIVATE RtAudio::rtaudio)
# ZeeSDR: the test hook ("_test" method, env ZEESDR_AUDIO_TEST_HOOKS) exists only in Debug builds
target_compile_definitions(audio_sink PRIVATE $<$<CONFIG:Debug>:ZEESDR_TESTING>)
