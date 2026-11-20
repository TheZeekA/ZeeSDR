cmake_minimum_required(VERSION 3.13)
project(network_sink)

file(GLOB SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

# ZeeSDR: the sockets come from zeesdr_net (Phase 3c; utils/networking.h is not used)
target_link_libraries(network_sink PRIVATE zeesdr_net)
