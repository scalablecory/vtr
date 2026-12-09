cmake_minimum_required(VERSION 3.28)
project(vtr-topology VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME topology KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME topology_test SOURCES tests/topology_test.cpp DEPS topology)
vtr_fuzz(NAME topology_parse_fuzz SOURCES fuzz/parse_fuzz.cpp DEPS topology
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME topology_bench SOURCES benchmarks/topology_bench.cpp DEPS topology)
vtr_example(NAME topology_example SOURCES examples/topology_example.cpp DEPS topology RUN FOOTPRINT topology)
