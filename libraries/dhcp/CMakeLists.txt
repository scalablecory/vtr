cmake_minimum_required(VERSION 3.28)
project(vtr-dhcp VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME dhcp KIND portable HEADER_ONLY DEPS core random coro time async-io pools)
vtr_test(NAME dhcp_test SOURCES tests/dhcp_test.cpp DEPS dhcp netstack executor simulation TIMEOUT 300)
if(TARGET dhcp_test)
  target_include_directories(dhcp_test PRIVATE ${VTR_ROOT}/libraries/netstack/tests)
endif()
