cmake_minimum_required(VERSION 3.28)
project(vtr-ethernet VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME ethernet KIND portable HEADER_ONLY DEPS core time async-io)
vtr_test(NAME ethernet_test SOURCES tests/ethernet_test.cpp DEPS ethernet)
