cmake_minimum_required(VERSION 3.28)
project(vtr-estimation VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME estimation KIND portable HEADER_ONLY DEPS core wide fmath linalg timebase)
vtr_test(NAME estimation_test SOURCES tests/estimation_test.cpp DEPS estimation robust stability
         TIMEOUT 300)
vtr_test(NAME estimation_clock_filter_test SOURCES tests/estimation_clock_filter_test.cpp
         DEPS estimation)
vtr_benchmark(NAME estimation_bench SOURCES benchmarks/estimation_bench.cpp DEPS estimation)
vtr_example(NAME estimation_first SOURCES examples/estimation_first.cpp DEPS estimation
  OUTPUT examples/estimation_first.out DRIVER examples/estimation_first.py FOOTPRINT estimation)
vtr_example(NAME estimation_set SOURCES examples/estimation_set.cpp DEPS estimation clocksim
  OUTPUT examples/estimation_set.out)
vtr_example(NAME estimation_network SOURCES examples/estimation_network.cpp DEPS estimation
  OUTPUT examples/estimation_network.svg)
vtr_example(NAME estimation_meter SOURCES examples/estimation_meter.cpp DEPS estimation
  OUTPUT examples/estimation_meter.out)
vtr_example(NAME estimation_trouble SOURCES examples/estimation_trouble.cpp DEPS estimation
  OUTPUT examples/estimation_trouble.out)
