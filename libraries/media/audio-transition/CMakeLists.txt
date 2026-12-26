cmake_minimum_required(VERSION 3.28)
project(vtr-audio-transition VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio-transition KIND portable HEADER_ONLY DEPS fmath audio-process signal-filter)
vtr_test(NAME audio_transition_test SOURCES tests/test.cpp DEPS audio-transition contour)
vtr_test(NAME audio_transition_switcher_test SOURCES tests/audio_transition_switcher_test.cpp
  DEPS audio-transition)
vtr_benchmark(NAME audio_transition_bench SOURCES benchmarks/bench.cpp DEPS audio-transition)
vtr_example(NAME change_first SOURCES examples/change_first.cpp
  DEPS audio-transition filter-design wav OUTPUT examples/change_first.out
  DRIVER examples/change_first.py)
vtr_example(NAME change_picture SOURCES examples/change_picture.cpp
  DEPS audio-transition filter-design OUTPUT examples/change_picture.svg)
vtr_example(NAME change_many SOURCES examples/change_many.cpp
  DEPS audio-transition filter-design OUTPUT examples/change_many.out)
vtr_example(NAME change_apart SOURCES examples/change_apart.cpp
  DEPS audio-transition filter-design OUTPUT examples/change_apart.out)
vtr_example(NAME change_mind SOURCES examples/change_mind.cpp DEPS audio-transition
  OUTPUT examples/change_mind.out FOOTPRINT audio-transition)
vtr_example(NAME change_refused SOURCES examples/change_refused.cpp DEPS audio-transition
  OUTPUT examples/change_refused.out)
