cmake_minimum_required(VERSION 3.28)
project(vtr-pools VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME pools KIND portable HEADER_ONLY DEPS core buffer allocators)
vtr_test(NAME pools_test SOURCES tests/pools_test.cpp DEPS pools)
vtr_test(NAME pools_paged_test SOURCES tests/pools_paged_test.cpp DEPS pools)
vtr_benchmark(NAME pools_bench SOURCES benchmarks/pools_bench.cpp DEPS pools)
vtr_example(NAME pools_example SOURCES examples/pools_example.cpp DEPS pools RUN FOOTPRINT pools)
