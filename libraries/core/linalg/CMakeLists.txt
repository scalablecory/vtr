cmake_minimum_required(VERSION 3.28)
project(vtr-linalg VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME linalg KIND portable HEADER_ONLY DEPS core fmath)
vtr_test(NAME linalg_test SOURCES tests/linalg_test.cpp tests/linalg_exact_test.cpp DEPS linalg)
vtr_test(NAME linalg_fit_test SOURCES tests/linalg_fit_test.cpp DEPS linalg)
vtr_benchmark(NAME linalg_bench SOURCES benchmarks/linalg_bench.cpp DEPS linalg)
vtr_example(NAME linalg_first SOURCES examples/linalg_first.cpp DEPS linalg
  OUTPUT examples/linalg_first.out FOOTPRINT linalg)
vtr_example(NAME linalg_outdoors SOURCES examples/linalg_outdoors.cpp DEPS linalg
  OUTPUT examples/linalg_outdoors.out)
vtr_example(NAME linalg_disk SOURCES examples/linalg_disk.cpp DEPS linalg
  OUTPUT examples/linalg_disk.out)
vtr_example(NAME linalg_granola SOURCES examples/linalg_granola.cpp DEPS linalg
  OUTPUT examples/linalg_granola.out)
vtr_example(NAME linalg_wire SOURCES examples/linalg_wire.cpp DEPS linalg parse charconv
  OUTPUT examples/linalg_wire.out)
