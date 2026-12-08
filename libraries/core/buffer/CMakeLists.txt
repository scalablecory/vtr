cmake_minimum_required(VERSION 3.28)
project(vtr-buffer VERSION 0.3.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME buffer KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME buffer_test SOURCES tests/buffer_test.cpp DEPS buffer)
vtr_benchmark(NAME buffer_bench SOURCES benchmarks/buffer_bench.cpp DEPS buffer)
vtr_example(NAME buffer_example SOURCES examples/buffer_example.cpp DEPS buffer RUN FOOTPRINT buffer)
