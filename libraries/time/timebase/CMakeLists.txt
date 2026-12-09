cmake_minimum_required(VERSION 3.28)
project(vtr-timebase VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME timebase KIND portable HEADER_ONLY DEPS core wide)
vtr_test(NAME timebase_test SOURCES tests/timebase_test.cpp DEPS timebase)
vtr_benchmark(NAME timebase_bench SOURCES benchmarks/timebase_bench.cpp DEPS timebase)
vtr_example(NAME timebase_example SOURCES examples/gnss_to_utc.cpp DEPS timebase
            RUN FOOTPRINT timebase)
