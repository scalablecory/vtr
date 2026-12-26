cmake_minimum_required(VERSION 3.28)
project(vtr-topology VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME topology KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME topology_test SOURCES tests/topology_test.cpp DEPS topology)
vtr_test(NAME topology_plans_test SOURCES tests/topology_plans_test.cpp DEPS topology)
vtr_fuzz(NAME topology_parse_fuzz SOURCES fuzz/parse_fuzz.cpp DEPS topology
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME topology_bench SOURCES benchmarks/topology_bench.cpp DEPS topology)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # asks Linux what machine this is
  vtr_example(NAME topology_here SOURCES examples/topology_here.cpp examples/place_workers.hpp
    DEPS topology-linux OUTPUT examples/topology_here.out)
endif()
vtr_example(NAME topology_workers
  SOURCES examples/topology_workers.cpp examples/place_workers.hpp DEPS topology
  OUTPUT examples/topology_workers.out FOOTPRINT topology)
vtr_example(NAME topology_nodes SOURCES examples/topology_nodes.cpp DEPS topology
  OUTPUT examples/topology_nodes.out)
vtr_example(NAME topology_pairs SOURCES examples/topology_pairs.cpp DEPS topology
  OUTPUT examples/topology_pairs.out)
vtr_example(NAME topology_lists SOURCES examples/topology_lists.cpp DEPS topology
  OUTPUT examples/topology_lists.out)
