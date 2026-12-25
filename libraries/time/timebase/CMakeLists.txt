cmake_minimum_required(VERSION 3.28)
project(vtr-timebase VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME timebase KIND portable HEADER_ONLY DEPS core time wide)
vtr_test(NAME timebase_test SOURCES tests/timebase_test.cpp DEPS timebase)
vtr_test(NAME timebase_units_test SOURCES tests/timebase_units_test.cpp DEPS timebase)
vtr_benchmark(NAME timebase_bench SOURCES benchmarks/timebase_bench.cpp DEPS timebase)
vtr_example(NAME timebase_first SOURCES examples/timebase_first.cpp DEPS timebase
  OUTPUT examples/timebase_first.out FOOTPRINT timebase)
vtr_example(NAME timebase_wall SOURCES examples/timebase_wall.cpp DEPS timebase
  OUTPUT examples/timebase_wall.out)
vtr_example(NAME timebase_counter SOURCES examples/timebase_counter.cpp DEPS timebase
  OUTPUT examples/timebase_counter.out)
vtr_example(NAME timebase_slew SOURCES examples/timebase_slew.cpp DEPS timebase
  OUTPUT examples/timebase_slew.out)
vtr_example(NAME timebase_trouble SOURCES examples/timebase_trouble.cpp DEPS timebase
  OUTPUT examples/timebase_trouble.out)
vtr_example(NAME timebase_check SOURCES examples/timebase_check.cpp DEPS timebase
  OUTPUT examples/timebase_check.out)
