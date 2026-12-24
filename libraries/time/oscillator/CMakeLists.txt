cmake_minimum_required(VERSION 3.28)
project(vtr-oscillator VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME oscillator KIND portable HEADER_ONLY DEPS core fmath linalg estimation stability)
vtr_test(NAME oscillator_test SOURCES tests/oscillator_test.cpp DEPS oscillator clocksim gpsdo
         TIMEOUT 600)
vtr_benchmark(NAME oscillator_bench SOURCES benchmarks/oscillator_bench.cpp DEPS oscillator)
# The drivers make the oscillators that the examples measure; ARGS says which.
vtr_example(NAME oscillator_first SOURCES examples/oscillator_first.cpp DEPS oscillator
  OUTPUT examples/oscillator_first.out DRIVER examples/oscillator_room.py ARGS week
  FOOTPRINT oscillator)
vtr_example(NAME oscillator_cellar SOURCES examples/oscillator_first.cpp DEPS oscillator
  OUTPUT examples/oscillator_cellar.out DRIVER examples/oscillator_room.py ARGS cellar)
vtr_example(NAME oscillator_alone SOURCES examples/oscillator_alone.cpp DEPS oscillator
  OUTPUT examples/oscillator_alone.svg DRIVER examples/oscillator_room.py ARGS two)
vtr_example(NAME oscillator_choose SOURCES examples/oscillator_choose.cpp DEPS oscillator
  OUTPUT examples/oscillator_choose.out DRIVER examples/oscillator_pulses.py)
vtr_example(NAME oscillator_known SOURCES examples/oscillator_known.cpp DEPS oscillator
  OUTPUT examples/oscillator_known.out)
