cmake_minimum_required(VERSION 3.28)
project(vtr-linalg VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME linalg KIND portable HEADER_ONLY DEPS fmath)
vtr_test(NAME linalg_test SOURCES tests/linalg_test.cpp tests/linalg_exact_test.cpp DEPS linalg)
vtr_benchmark(NAME linalg_bench SOURCES benchmarks/linalg_bench.cpp DEPS linalg)
vtr_example(NAME linalg_example SOURCES examples/fit_line.cpp DEPS linalg RUN FOOTPRINT linalg)
