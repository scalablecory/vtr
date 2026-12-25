cmake_minimum_required(VERSION 3.28)
project(vtr-wide-text VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME wide-text KIND portable HEADER_ONLY DEPS core wide charconv)
vtr_test(NAME wide_text_test SOURCES tests/wide_text_test.cpp DEPS wide-text)
vtr_test(NAME wide_text32_test SOURCES tests/wide_text32_test.cpp DEPS wide-text)
vtr_fuzz(NAME wide_text_fuzz SOURCES fuzz/wide_text_fuzz.cpp DEPS wide-text
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME wide_text_bench SOURCES benchmarks/wide_text_bench.cpp DEPS wide-text)
vtr_example(NAME wide_typed SOURCES examples/wide_typed.cpp DEPS wide-text
  OUTPUT examples/wide_typed.out FOOTPRINT wide-text)
vtr_example(NAME wide_constant SOURCES examples/wide_constant.cpp DEPS wide-text
  OUTPUT examples/wide_constant.out)
