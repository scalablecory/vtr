cmake_minimum_required(VERSION 3.28)
project(vtr-netstack VERSION 0.3.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME netstack KIND portable DEPS core random coro time buffer pools async-io ethernet ip udp tcp
  SOURCES src/stack.cpp)
vtr_test(NAME netstack_test SOURCES tests/netstack_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_ipv4_test SOURCES tests/ipv4_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_benchmark(NAME netstack_bench SOURCES benchmarks/netstack_bench.cpp DEPS netstack coro)
vtr_fuzz(NAME netstack_input_fuzz SOURCES fuzz/stack_input_fuzz.cpp DEPS netstack coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME netstack_example SOURCES examples/netstack_example.cpp DEPS netstack RUN FOOTPRINT netstack)
