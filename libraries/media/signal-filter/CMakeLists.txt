cmake_minimum_required(VERSION 3.28)
project(vtr-signal-filter VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME signal-filter KIND portable HEADER_ONLY DEPS fmath)
vtr_test(NAME signal_filter_test SOURCES tests/section_test.cpp DEPS signal-filter)
vtr_benchmark(NAME signal_filter_bench SOURCES benchmarks/section_bench.cpp DEPS signal-filter)
vtr_example(NAME signal_filter_example SOURCES examples/section.cpp DEPS signal-filter RUN FOOTPRINT signal-filter)
