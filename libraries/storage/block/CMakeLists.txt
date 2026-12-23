cmake_minimum_required(VERSION 3.28)
project(vtr-block VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME block KIND portable HEADER_ONLY DEPS core buffer coro async-io)
vtr_test(NAME block_test SOURCES tests/block_test.cpp DEPS block pools)
vtr_test(NAME block_cache_test SOURCES tests/block_cache_test.cpp DEPS block)
vtr_example(NAME block_example SOURCES examples/block_example.cpp DEPS block RUN FOOTPRINT block)
vtr_benchmark(NAME block_bench SOURCES benchmarks/block_bench.cpp DEPS block)
