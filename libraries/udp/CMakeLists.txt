cmake_minimum_required(VERSION 3.28)
project(vtr-udp VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME udp KIND portable HEADER_ONLY DEPS ip)
vtr_test(NAME udp_test SOURCES tests/udp_test.cpp DEPS udp)
