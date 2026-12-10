cmake_minimum_required(VERSION 3.28)
project(vtr-allocators VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME allocators KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME allocators_test SOURCES tests/allocators_test.cpp DEPS allocators)
vtr_test(NAME allocator_family_test SOURCES tests/family_test.cpp DEPS allocators TIMEOUT 300)
vtr_test(NAME single_instance_checks_test SOURCES tests/single_instance_checks_test.cpp
         DEPS allocators)
vtr_benchmark(NAME allocators_bench SOURCES benchmarks/allocators_bench.cpp DEPS allocators)
vtr_example(NAME allocators_example SOURCES examples/allocators_example.cpp DEPS allocators RUN FOOTPRINT allocators)
