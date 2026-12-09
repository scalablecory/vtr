cmake_minimum_required(VERSION 3.28)
project(vtr-estimation VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME estimation KIND portable HEADER_ONLY DEPS core wide fmath linalg)
vtr_test(NAME estimation_test SOURCES tests/estimation_test.cpp DEPS estimation robust stability
         TIMEOUT 300)
vtr_benchmark(NAME estimation_bench SOURCES benchmarks/estimation_bench.cpp DEPS estimation)
vtr_example(NAME estimation_example SOURCES examples/clock_filter.cpp DEPS estimation
            RUN FOOTPRINT estimation)
