cmake_minimum_required(VERSION 3.28)
project(vtr-fmath VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME fmath KIND portable HEADER_ONLY DEPS wide)
# The full accuracy sweep is slow in unoptimized standalone builds on shared
# hosts (113 s at load 49, and a 120 s dependency-test timeout). Keep every case
# and accuracy threshold; give this bounded numerical sweep its own budget.
vtr_test(NAME fmath_test SOURCES tests/fmath_test.cpp DEPS fmath TIMEOUT 600)
vtr_test(NAME fmath_sqrt_test SOURCES tests/fmath_sqrt_test.cpp DEPS fmath)
vtr_benchmark(NAME fmath_bench SOURCES benchmarks/fmath_bench.cpp DEPS fmath)
vtr_example(NAME fmath_first SOURCES examples/fmath_first.cpp DEPS fmath
  OUTPUT examples/fmath_first.out)
vtr_example(NAME fmath_dice SOURCES examples/fmath_dice.cpp DEPS fmath
  OUTPUT examples/fmath_dice.out FOOTPRINT fmath)
vtr_example(NAME fmath_poll SOURCES examples/fmath_poll.cpp DEPS fmath
  OUTPUT examples/fmath_poll.out)
