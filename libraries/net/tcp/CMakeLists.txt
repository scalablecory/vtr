cmake_minimum_required(VERSION 3.28)
project(vtr-tcp VERSION 0.3.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME tcp KIND portable DEPS core time async-io ip SOURCES src/tcp.cpp)
vtr_test(NAME tcp_test SOURCES tests/tcp_test.cpp DEPS tcp)
vtr_fuzz(NAME tcp_connection_fuzz SOURCES fuzz/connection_fuzz.cpp DEPS tcp
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME tcp_bench SOURCES benchmarks/tcp_bench.cpp DEPS tcp)
vtr_example(NAME tcp_example SOURCES examples/tcp_example.cpp DEPS tcp RUN FOOTPRINT tcp)
