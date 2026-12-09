cmake_minimum_required(VERSION 3.28)
project(vtr-robust VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME robust KIND portable HEADER_ONLY DEPS core wide fmath linalg)
vtr_test(NAME robust_test SOURCES tests/robust_test.cpp DEPS robust)
vtr_benchmark(NAME robust_bench SOURCES benchmarks/robust_bench.cpp DEPS robust)
vtr_example(NAME robust_example SOURCES examples/screen_samples.cpp DEPS robust
            RUN FOOTPRINT robust)
