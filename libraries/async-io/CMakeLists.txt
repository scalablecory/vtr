cmake_minimum_required(VERSION 3.28)
project(vtr-async-io VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME async-io KIND portable HEADER_ONLY DEPS core buffer coro time)
vtr_test(NAME async_io_test SOURCES tests/async_io_test.cpp DEPS async-io pools)
