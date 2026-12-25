cmake_minimum_required(VERSION 3.28)
project(vtr-audio-sample VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio-sample KIND portable HEADER_ONLY DEPS core fmath)
vtr_test(NAME sample_test SOURCES tests/test.cpp DEPS audio-sample)
vtr_test(NAME sample_sound_test SOURCES tests/audio_sample_sound_test.cpp DEPS audio-sample)
vtr_benchmark(NAME sample_bench SOURCES benchmarks/bench.cpp DEPS audio-sample)
vtr_example(NAME sample_first SOURCES examples/sample_first.cpp DEPS audio-sample
  OUTPUT examples/sample_first.out FOOTPRINT audio-sample)
vtr_example(NAME sample_picture SOURCES examples/sample_picture.cpp DEPS audio-sample
  OUTPUT examples/sample_picture.svg)
vtr_example(NAME sample_louder SOURCES examples/sample_louder.cpp DEPS audio-sample
  OUTPUT examples/sample_louder.out DRIVER examples/sample_louder.py)
vtr_example(NAME sample_pipe SOURCES examples/sample_pipe.cpp DEPS audio-sample
  OUTPUT examples/sample_pipe.out DRIVER examples/sample_pipe.py)
vtr_example(NAME sample_fade SOURCES examples/sample_fade.cpp DEPS audio-sample
  OUTPUT examples/sample_fade.out)
vtr_example(NAME sample_refused SOURCES examples/sample_refused.cpp DEPS audio-sample
  OUTPUT examples/sample_refused.out)
vtr_fuzz(NAME audio_sample_fuzz SOURCES fuzz/fuzz.cpp DEPS audio-sample CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
