cmake_minimum_required(VERSION 3.28)
project(vtr-signal-envelope VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME signal-envelope KIND portable HEADER_ONLY DEPS fmath)
vtr_test(NAME envelope_test SOURCES tests/test.cpp DEPS signal-envelope)
vtr_benchmark(NAME envelope_bench SOURCES benchmarks/bench.cpp DEPS signal-envelope)
vtr_example(NAME envelope_first SOURCES examples/envelope_first.cpp DEPS signal-envelope
  OUTPUT examples/envelope_first.out FOOTPRINT signal-envelope)
vtr_example(NAME envelope_picture SOURCES examples/envelope_picture.cpp DEPS signal-envelope
  OUTPUT examples/envelope_picture.svg)
vtr_example(NAME envelope_beats SOURCES examples/envelope_beats.cpp DEPS signal-envelope
  OUTPUT examples/envelope_beats.out)
vtr_example(NAME envelope_knob SOURCES examples/envelope_knob.cpp DEPS signal-envelope
  OUTPUT examples/envelope_knob.out)
