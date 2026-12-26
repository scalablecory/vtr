cmake_minimum_required(VERSION 3.28)
project(vtr-signal-resample VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME signal-resample KIND portable DEPS core fmath SOURCES src/filter_table.cpp)
vtr_test(NAME signal_resample_test SOURCES tests/signal_resample_test.cpp DEPS signal-resample)
if(CMAKE_CROSSCOMPILING_EMULATOR AND TARGET signal_resample_test) # fewer frames, in the minute
  target_compile_definitions(signal_resample_test PRIVATE SIGNAL_RESAMPLE_TESTS_EMULATED)
endif()
vtr_fuzz(NAME signal_resample_fuzz SOURCES fuzz/signal_resample_fuzz.cpp DEPS signal-resample
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME signal_resample_bench SOURCES benchmarks/signal_resample_bench.cpp
  DEPS signal-resample)
vtr_example(NAME resample_file SOURCES examples/resample_file.cpp DEPS signal-resample wav
  OUTPUT examples/resample_file.out DRIVER examples/resample_file.py)
vtr_example(NAME resample_whistle SOURCES examples/resample_whistle.cpp DEPS signal-resample
  OUTPUT examples/resample_whistle.out FOOTPRINT signal-resample)
vtr_example(NAME resample_card SOURCES examples/resample_card.cpp DEPS signal-resample
  OUTPUT examples/resample_card.out)
vtr_example(NAME resample_picture SOURCES examples/resample_picture.cpp DEPS signal-resample
  OUTPUT examples/resample_picture.svg)
vtr_example(NAME resample_refused SOURCES examples/resample_refused.cpp DEPS signal-resample
  OUTPUT examples/resample_refused.out)
