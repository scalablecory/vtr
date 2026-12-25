cmake_minimum_required(VERSION 3.28)
project(vtr-topology-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME topology-linux KIND hosted DEPS topology SOURCES src/linux.cpp)
vtr_test(NAME topology_linux_test SOURCES tests/linux_test.cpp DEPS topology-linux)
vtr_test(NAME topology_linux_limits_test SOURCES tests/topology_linux_limits_test.cpp
  DEPS topology-linux)
vtr_benchmark(NAME topology_linux_bench SOURCES benchmarks/discover_bench.cpp DEPS topology-linux)
vtr_example(NAME topology_linux_example SOURCES examples/discover.cpp DEPS topology-linux
  OUTPUT examples/discover.out FOOTPRINT topology-linux)
