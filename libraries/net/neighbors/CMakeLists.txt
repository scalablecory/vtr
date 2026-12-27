cmake_minimum_required(VERSION 3.28)
project(vtr-neighbors VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME neighbors KIND portable HEADER_ONLY
  DEPS core coro time buffer pools allocators random async-io executor sync dns mdns network)
vtr_test(NAME neighbors_test SOURCES tests/neighbors_names.cpp tests/neighbors_contract.cpp
  DEPS neighbors network-testing TIMEOUT 60)
vtr_test(NAME neighbors_services_test
  SOURCES tests/neighbors_services.cpp tests/neighbors_book.cpp tests/neighbors_connect.cpp
  DEPS neighbors network-testing web-client TIMEOUT 60)
vtr_fuzz(NAME neighbors_services_fuzz SOURCES fuzz/services_fuzz.cpp DEPS neighbors
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME coffee_at_home SOURCES examples/coffee_at_home.cpp DEPS neighbors network-testing
  OUTPUT examples/coffee_at_home.out FOOTPRINT neighbors)
vtr_benchmark(NAME neighbors_bench SOURCES benchmarks/neighbors_bench.cpp
  DEPS neighbors network-testing)
