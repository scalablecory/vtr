cmake_minimum_required(VERSION 3.28)
project(vtr-simulation VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only: uses the standard library heap and containers (see README). netstack and
# executor for vtr/net/testing/sim_network.hpp, the simulated network of native stacks.
vtr_library(NAME simulation KIND portable DEPS async-io allocators pools random netstack executor
  SOURCES src/world.cpp src/devices.cpp src/exchange_stream.cpp)
vtr_test(NAME simulation_contracts_test SOURCES tests/contracts_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_exchange_test SOURCES tests/simulation_exchange_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_selected_exchange_test SOURCES tests/simulation_selected_exchange_test.cpp
  DEPS simulation pools)
# It replaces operator new, which ThreadSanitizer's runtime defines too: it does not link there.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME simulation_selected_allocation_test SOURCES tests/simulation_selected_allocation_test.cpp
    DEPS simulation pools)
endif()
vtr_test(NAME simulation_lifetime_test SOURCES tests/lifetime_test.cpp DEPS simulation pools)
vtr_benchmark(NAME simulation_bench SOURCES benchmarks/simulation_bench.cpp DEPS simulation pools)
vtr_example(NAME simulation_example SOURCES examples/simulation_example.cpp DEPS simulation executor RUN FOOTPRINT simulation)
