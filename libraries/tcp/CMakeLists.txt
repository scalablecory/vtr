cmake_minimum_required(VERSION 3.28)
project(vtr-tcp VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME tcp KIND portable DEPS core time async-io ip SOURCES src/tcp.cpp)
vtr_test(NAME tcp_test SOURCES tests/tcp_test.cpp DEPS tcp)
