cmake_minimum_required(VERSION 3.28)
project(vtr-net-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME net-windows KIND hosted
  DEPS core coro time random random-windows async-io executor dns dns-windows iocp network x509
    x509-windows
  SOURCES src/system_network.cpp)
vtr_test(NAME net_windows_test SOURCES tests/net_windows_test.cpp DEPS net-system)
