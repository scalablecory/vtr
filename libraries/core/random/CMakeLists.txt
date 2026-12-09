cmake_minimum_required(VERSION 3.28)
project(vtr-random VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME random KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME random_test SOURCES tests/random_test.cpp DEPS random)
vtr_benchmark(NAME random_bench SOURCES benchmarks/random_bench.cpp DEPS random)
vtr_example(NAME random_example SOURCES examples/keys.cpp DEPS random RUN FOOTPRINT random)
