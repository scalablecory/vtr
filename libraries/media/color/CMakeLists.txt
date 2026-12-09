cmake_minimum_required(VERSION 3.28)
project(vtr-color VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME color KIND portable HEADER_ONLY DEPS fmath)
vtr_test(NAME color_test SOURCES tests/color_test.cpp DEPS color)
vtr_benchmark(NAME color_bench SOURCES benchmarks/color_bench.cpp DEPS color)
vtr_example(NAME color_example SOURCES examples/palette.cpp DEPS color RUN FOOTPRINT color)
