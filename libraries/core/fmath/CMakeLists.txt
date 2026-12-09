cmake_minimum_required(VERSION 3.28)
project(vtr-fmath VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME fmath KIND portable HEADER_ONLY DEPS wide)
vtr_test(NAME fmath_test SOURCES tests/fmath_test.cpp DEPS fmath)
vtr_benchmark(NAME fmath_bench SOURCES benchmarks/fmath_bench.cpp DEPS fmath)
vtr_example(NAME fmath_example SOURCES examples/confidence.cpp DEPS fmath RUN FOOTPRINT fmath)
