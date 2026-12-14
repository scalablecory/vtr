cmake_minimum_required(VERSION 3.28)
project(vtr-core VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME core KIND portable HEADER_ONLY)
vtr_test(NAME core_test SOURCES tests/core_test.cpp DEPS core)
vtr_test(NAME core_failure_test SOURCES tests/core_failure_test.cpp DEPS core)
vtr_benchmark(NAME core_bench SOURCES benchmarks/core_bench.cpp DEPS core)
vtr_example(NAME core_example SOURCES examples/core_example.cpp DEPS core RUN FOOTPRINT core)
