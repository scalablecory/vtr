cmake_minimum_required(VERSION 3.28)
project(vtr-mdns VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME mdns KIND portable HEADER_ONLY DEPS core random coro time async-io pools)
vtr_test(NAME mdns_test SOURCES tests/mdns_test.cpp DEPS mdns netstack executor simulation TIMEOUT 300)
if(TARGET mdns_test)
  target_include_directories(mdns_test PRIVATE ${VTR_ROOT}/libraries/netstack/tests)
endif()
