cmake_minimum_required(VERSION 3.28)
project(vtr-gain-curve VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME gain-curve KIND portable HEADER_ONLY DEPS fmath)
vtr_test(NAME gain_curve_test SOURCES tests/test.cpp DEPS gain-curve)
vtr_test(NAME gain_curve_leveler_test SOURCES tests/gain_curve_leveler_test.cpp DEPS gain-curve)
vtr_benchmark(NAME gain_curve_bench SOURCES benchmarks/bench.cpp DEPS gain-curve)
vtr_example(NAME curve_first SOURCES examples/curve_first.cpp DEPS gain-curve
  OUTPUT examples/curve_first.out FOOTPRINT gain-curve)
vtr_example(NAME curve_picture SOURCES examples/curve_picture.cpp DEPS gain-curve
  OUTPUT examples/curve_picture.svg)
vtr_example(NAME curve_voice SOURCES examples/curve_voice.cpp DEPS gain-curve
  OUTPUT examples/curve_voice.out)
vtr_example(NAME curve_refused SOURCES examples/curve_refused.cpp DEPS gain-curve
  OUTPUT examples/curve_refused.out)
