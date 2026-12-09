cmake_minimum_required(VERSION 3.28)
project(vtr-simulation VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only: uses the standard library heap and containers (see README).
vtr_library(NAME simulation KIND portable DEPS async-io allocators random
  SOURCES src/world.cpp src/devices.cpp)
vtr_test(NAME simulation_contracts_test SOURCES tests/contracts_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_lifetime_test SOURCES tests/lifetime_test.cpp DEPS simulation pools)
vtr_benchmark(NAME simulation_bench SOURCES benchmarks/simulation_bench.cpp DEPS simulation)
vtr_example(NAME simulation_example SOURCES examples/simulation_example.cpp DEPS simulation executor RUN FOOTPRINT simulation)
