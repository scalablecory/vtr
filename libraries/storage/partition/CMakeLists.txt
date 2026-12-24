cmake_minimum_required(VERSION 3.28)
project(vtr-partition VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME partition KIND portable HEADER_ONLY DEPS core coro async-io)
vtr_test(NAME partition_test SOURCES tests/partition_test.cpp DEPS partition block)
vtr_fuzz(NAME partition_fuzz SOURCES fuzz/partition_fuzz.cpp DEPS partition block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME partition_first SOURCES examples/partition_first.cpp examples/partition_list.hpp
  DEPS partition block OUTPUT examples/partition_first.out FOOTPRINT partition)
vtr_example(NAME partition_file SOURCES examples/partition_file.cpp examples/partition_list.hpp
  DEPS partition uring executor OUTPUT examples/partition_file.out
  DRIVER examples/partition_file.py)
vtr_example(NAME partition_open SOURCES examples/partition_open.cpp DEPS partition block
  OUTPUT examples/partition_open.out)
vtr_example(NAME partition_trouble SOURCES examples/partition_trouble.cpp
  examples/partition_list.hpp DEPS partition block OUTPUT examples/partition_trouble.out)
vtr_benchmark(NAME partition_bench SOURCES benchmarks/partition_bench.cpp DEPS partition block)
