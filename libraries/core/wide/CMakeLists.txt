cmake_minimum_required(VERSION 3.28)
project(vtr-wide VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME wide KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME wide_test SOURCES tests/wide_test.cpp DEPS wide)
vtr_test(NAME wide32_test SOURCES tests/wide32_test.cpp DEPS wide)
vtr_benchmark(NAME wide_bench SOURCES benchmarks/wide_bench.cpp DEPS wide)
vtr_example(NAME wide_example SOURCES examples/exact_sums.cpp DEPS wide RUN FOOTPRINT wide)
