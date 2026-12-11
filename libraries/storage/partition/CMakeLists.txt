cmake_minimum_required(VERSION 3.28)
project(vtr-partition VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME partition KIND portable HEADER_ONLY DEPS core coro async-io)
vtr_test(NAME partition_test SOURCES tests/partition_test.cpp DEPS partition block)
vtr_fuzz(NAME partition_fuzz SOURCES fuzz/partition_fuzz.cpp DEPS partition block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME partition_example SOURCES examples/partition_example.cpp DEPS partition block
  RUN FOOTPRINT partition)
vtr_benchmark(NAME partition_bench SOURCES benchmarks/partition_bench.cpp DEPS partition block)
