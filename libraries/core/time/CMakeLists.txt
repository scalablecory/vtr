cmake_minimum_required(VERSION 3.28)
project(vtr-time VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME time KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME time_test SOURCES tests/time_test.cpp DEPS time)
vtr_benchmark(NAME time_bench SOURCES benchmarks/time_bench.cpp DEPS time)
vtr_example(NAME time_example SOURCES examples/time_example.cpp DEPS time
  OUTPUT examples/time_example.out)
vtr_example(NAME time_kitchen SOURCES examples/time_kitchen.cpp DEPS time
  OUTPUT examples/time_kitchen.out FOOTPRINT time)
vtr_example(NAME time_blink SOURCES examples/time_blink.cpp DEPS time
  OUTPUT examples/time_blink.out)
vtr_example(NAME time_board SOURCES examples/time_board.cpp DEPS time
  OUTPUT examples/time_board.out)
vtr_example(NAME time_never SOURCES examples/time_never.cpp DEPS time
  OUTPUT examples/time_never.out)
vtr_example(NAME time_egg_test SOURCES examples/time_egg_test.cpp examples/egg_timer.hpp
  DEPS time OUTPUT examples/time_egg_test.out)
vtr_fuzz(NAME timer_heap_fuzz SOURCES fuzz/timer_heap_fuzz.cpp DEPS time
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
