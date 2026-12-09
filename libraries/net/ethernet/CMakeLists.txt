cmake_minimum_required(VERSION 3.28)
project(vtr-ethernet VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ethernet KIND portable HEADER_ONLY DEPS core time async-io)
vtr_test(NAME ethernet_test SOURCES tests/ethernet_test.cpp DEPS ethernet)
vtr_example(NAME ethernet_example SOURCES examples/ethernet_example.cpp DEPS ethernet RUN FOOTPRINT ethernet)
vtr_benchmark(NAME ethernet_bench SOURCES benchmarks/ethernet_bench.cpp DEPS ethernet)
