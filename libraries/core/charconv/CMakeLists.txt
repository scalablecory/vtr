cmake_minimum_required(VERSION 3.28)
project(vtr-charconv VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The integer conversions are templates in the headers; each double conversion is an
# object of its own, so a program links only the ones it calls.
vtr_library(NAME charconv KIND portable DEPS core
  SOURCES src/decimal.cpp src/to_double.cpp src/format_double.cpp)
vtr_test(NAME charconv_test SOURCES tests/charconv_test.cpp DEPS charconv)
vtr_fuzz(NAME charconv_fuzz SOURCES fuzz/charconv_fuzz.cpp DEPS charconv
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME charconv_bench SOURCES benchmarks/charconv_bench.cpp DEPS charconv)
