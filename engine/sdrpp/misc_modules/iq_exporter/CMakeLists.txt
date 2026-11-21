cmake_minimum_required(VERSION 3.13)
project(iq_exporter)

file(GLOB SRC "src/*.cpp")

include(${SDRPP_MODULE_CMAKE})

# ZeeSDR: the sockets come from zeesdr_net (Phase 3c; utils/net.h is not used)
target_link_libraries(iq_exporter PRIVATE zeesdr_net)
