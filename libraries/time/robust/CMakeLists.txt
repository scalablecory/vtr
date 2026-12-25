cmake_minimum_required(VERSION 3.28)
project(vtr-robust VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME robust KIND portable HEADER_ONLY DEPS core wide fmath linalg)
vtr_test(NAME robust_test SOURCES tests/robust_test.cpp DEPS robust)
vtr_test(NAME robust_outliers_test SOURCES tests/robust_outliers_test.cpp DEPS robust)
vtr_benchmark(NAME robust_bench SOURCES benchmarks/robust_bench.cpp DEPS robust)
# The driver makes the readings of the sensors; ARGS says which.
vtr_example(NAME robust_first SOURCES examples/robust_first.cpp DEPS robust
  OUTPUT examples/robust_first.out DRIVER examples/robust_sensors.py ARGS freezer
  FOOTPRINT robust)
vtr_example(NAME robust_creep SOURCES examples/robust_creep.cpp DEPS robust
  OUTPUT examples/robust_creep.svg)
vtr_example(NAME robust_slow SOURCES examples/robust_slow.cpp DEPS robust
  OUTPUT examples/robust_slow.out DRIVER examples/robust_sensors.py ARGS pages)
vtr_example(NAME robust_trouble SOURCES examples/robust_trouble.cpp DEPS robust
  OUTPUT examples/robust_trouble.out)
vtr_example(NAME robust_rates SOURCES examples/robust_rates.cpp DEPS robust
  OUTPUT examples/robust_rates.out)
if(TARGET robust_rates)
  # It counts over 20 million readings: 0.9 s at -O2.
  target_compile_options(robust_rates PRIVATE -O2)
endif()
