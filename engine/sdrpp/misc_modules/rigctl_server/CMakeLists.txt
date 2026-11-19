cmake_minimum_required(VERSION 3.13)
project(rigctl_server)

file(GLOB SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

target_include_directories(rigctl_server PRIVATE "src/")
# ZeeSDR: the recorder, meteor demodulator and radio interface headers (modCom) are no longer used; the sockets come
# from zeesdr_net (Phase 3b).
target_link_libraries(rigctl_server PRIVATE zeesdr_net)
