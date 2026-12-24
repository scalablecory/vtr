cmake_minimum_required(VERSION 3.28)
project(vtr-wide VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME wide KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME wide_test SOURCES tests/wide_test.cpp DEPS wide)
vtr_test(NAME wide32_test SOURCES tests/wide32_test.cpp DEPS wide)
vtr_test(NAME wide_gnu_test SOURCES tests/wide_gnu_test.cpp DEPS wide)
if(TARGET wide_gnu_test)
  set_target_properties(wide_gnu_test PROPERTIES CXX_EXTENSIONS ON)
endif()
vtr_benchmark(NAME wide_bench SOURCES benchmarks/wide_bench.cpp DEPS wide)
vtr_example(NAME wide_first SOURCES examples/wide_first.cpp DEPS wide
  OUTPUT examples/wide_first.out FOOTPRINT wide)
vtr_example(NAME wide_spread SOURCES examples/wide_spread.cpp DEPS wide
  OUTPUT examples/wide_spread.out)
vtr_example(NAME wide_limit SOURCES examples/wide_limit.cpp DEPS wide
  OUTPUT examples/wide_limit.out)
