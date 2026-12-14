cmake_minimum_required(VERSION 3.28)
project(vtr-uri VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME uri KIND portable DEPS core allocators
  SOURCES src/uri.cpp src/percent.cpp src/normalize.cpp)
vtr_test(NAME uri_test SOURCES tests/uri_test.cpp DEPS uri)
vtr_test(NAME uri_resolve_test SOURCES tests/uri_resolve_test.cpp DEPS uri)
vtr_fuzz(NAME uri_fuzz SOURCES fuzz/uri_fuzz.cpp DEPS uri CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME uri_bench SOURCES benchmarks/uri_bench.cpp DEPS uri)
vtr_example(NAME uri_example SOURCES examples/uri_example.cpp DEPS uri RUN FOOTPRINT uri)
