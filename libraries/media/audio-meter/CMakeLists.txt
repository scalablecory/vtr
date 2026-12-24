cmake_minimum_required(VERSION 3.28)
project(vtr-audio-meter VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio-meter KIND portable HEADER_ONLY DEPS core fmath)
vtr_test(NAME audio_meter_test SOURCES tests/test.cpp DEPS audio-meter)
vtr_benchmark(NAME audio_meter_bench SOURCES benchmarks/bench.cpp DEPS audio-meter)
vtr_example(NAME meter_first SOURCES examples/meter_first.cpp DEPS audio-meter
  OUTPUT examples/meter_first.out FOOTPRINT audio-meter)
vtr_example(NAME meter_picture SOURCES examples/meter_picture.cpp DEPS audio-meter
  OUTPUT examples/meter_picture.svg)
vtr_example(NAME meter_bars SOURCES examples/meter_bars.cpp DEPS audio-meter
  OUTPUT examples/meter_bars.out)
vtr_example(NAME meter_match SOURCES examples/meter_match.cpp DEPS audio-meter
  OUTPUT examples/meter_match.out)
vtr_example(NAME meter_refused SOURCES examples/meter_refused.cpp DEPS audio-meter
  OUTPUT examples/meter_refused.out)
