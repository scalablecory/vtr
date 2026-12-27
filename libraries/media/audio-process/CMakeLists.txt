cmake_minimum_required(VERSION 3.28)
project(vtr-audio-process VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio-process KIND portable HEADER_ONLY DEPS core signal-filter)
vtr_test(NAME audio_process_test SOURCES tests/test.cpp DEPS audio-process)
vtr_benchmark(NAME audio_process_bench SOURCES benchmarks/bench.cpp DEPS audio-process)
vtr_example(NAME process_first SOURCES examples/process_first.cpp
  DEPS audio-process filter-design wav OUTPUT examples/process_first.out
  DRIVER examples/process_saves.py ARGS telephone.wav)
vtr_example(NAME process_picture SOURCES examples/process_picture.cpp
  DEPS audio-process filter-design OUTPUT examples/process_picture.svg)
vtr_example(NAME process_live SOURCES examples/process_live.cpp
  DEPS audio-process filter-design OUTPUT examples/process_live.out)
vtr_example(NAME process_fuzz SOURCES examples/process_fuzz.cpp
  DEPS audio-process filter-design wav OUTPUT examples/process_fuzz.out
  DRIVER examples/process_saves.py ARGS fuzz.wav)
vtr_example(NAME process_refused SOURCES examples/process_refused.cpp DEPS audio-process
  OUTPUT examples/process_refused.out FOOTPRINT audio-process)
