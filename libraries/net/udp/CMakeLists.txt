cmake_minimum_required(VERSION 3.28)
project(vtr-udp VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME udp KIND portable HEADER_ONLY DEPS ip)
vtr_test(NAME udp_test SOURCES tests/udp_test.cpp DEPS udp)
vtr_example(NAME udp_example SOURCES examples/udp_example.cpp DEPS udp RUN FOOTPRINT udp)
vtr_benchmark(NAME udp_bench SOURCES benchmarks/udp_bench.cpp DEPS udp)
