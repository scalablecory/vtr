cmake_minimum_required(VERSION 3.28)
project(vtr-oscillator VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME oscillator KIND portable HEADER_ONLY DEPS core fmath linalg estimation stability)
vtr_test(NAME oscillator_test SOURCES tests/oscillator_test.cpp DEPS oscillator clocksim gpsdo
         TIMEOUT 300)
vtr_benchmark(NAME oscillator_bench SOURCES benchmarks/oscillator_bench.cpp DEPS oscillator)
vtr_example(NAME oscillator_example SOURCES examples/oscillator_example.cpp DEPS oscillator RUN
            FOOTPRINT oscillator)
