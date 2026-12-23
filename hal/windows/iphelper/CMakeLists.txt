cmake_minimum_required(VERSION 3.28)
project(vtr-iphelper VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME iphelper KIND hosted DEPS core async-io SOURCES src/network.cpp)
target_link_libraries(vtr_iphelper PUBLIC iphlpapi)
vtr_test(NAME iphelper_test SOURCES tests/iphelper_test.cpp DEPS iphelper iocp)
target_link_libraries(iphelper_test PRIVATE ws2_32)
vtr_example(NAME iphelper_example SOURCES examples/show_network.cpp DEPS iphelper RUN)
