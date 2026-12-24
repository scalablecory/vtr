cmake_minimum_required(VERSION 3.28)
project(vtr-simulation VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only: uses the standard library heap and containers (see README). netstack and
# executor for vtr/net/testing/sim_network.hpp, the simulated network of native stacks.
vtr_library(NAME simulation KIND portable DEPS async-io allocators pools random netstack executor
  SOURCES src/world.cpp src/devices.cpp src/exchange_stream.cpp)
vtr_test(NAME simulation_contracts_test SOURCES tests/contracts_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_exchange_test SOURCES tests/simulation_exchange_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_lifetime_test SOURCES tests/lifetime_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_stop_sweep_test SOURCES tests/simulation_stop_sweep_test.cpp DEPS simulation executor netstack)
vtr_benchmark(NAME simulation_bench SOURCES benchmarks/simulation_bench.cpp DEPS simulation pools)
vtr_example(NAME simulation_pizza
  SOURCES examples/simulation_pizza.cpp examples/evening.hpp examples/pizza.hpp
  DEPS simulation executor pools OUTPUT examples/simulation_pizza.out FOOTPRINT simulation)
vtr_example(NAME simulation_search
  SOURCES examples/simulation_search.cpp examples/evening.hpp examples/pizza.hpp
  DEPS simulation executor pools OUTPUT examples/simulation_search.out)
vtr_example(NAME simulation_memory SOURCES examples/simulation_memory.cpp examples/pizza.hpp
  DEPS simulation executor pools OUTPUT examples/simulation_memory.out)
vtr_example(NAME simulation_pieces SOURCES examples/simulation_pieces.cpp
  DEPS simulation executor pools OUTPUT examples/simulation_pieces.out)
