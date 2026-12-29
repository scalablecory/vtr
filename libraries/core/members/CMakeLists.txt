cmake_minimum_required(VERSION 3.28)
project(vtr-members VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME members KIND portable HEADER_ONLY)
vtr_test(NAME members_test SOURCES tests/members_test.cpp DEPS members)
vtr_benchmark(NAME members_bench SOURCES benchmarks/members_bench.cpp DEPS members)
vtr_example(NAME members_changed SOURCES examples/members_changed.cpp DEPS members
  OUTPUT examples/members_changed.out FOOTPRINT members)
vtr_example(NAME members_set SOURCES examples/members_set.cpp DEPS members
  OUTPUT examples/members_set.out ARGS workers=16 verbose colour=red)
