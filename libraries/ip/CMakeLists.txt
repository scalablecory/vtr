cmake_minimum_required(VERSION 3.28)
project(vtr-ip VERSION 0.2.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME ip KIND portable HEADER_ONLY DEPS core async-io)
vtr_test(NAME ip_test SOURCES tests/ip_test.cpp DEPS ip)
vtr_example(NAME ip_example SOURCES examples/ip_example.cpp DEPS ip RUN FOOTPRINT ip)
vtr_benchmark(NAME ip_bench SOURCES benchmarks/ip_bench.cpp DEPS ip)
