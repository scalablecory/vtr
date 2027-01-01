cmake_minimum_required(VERSION 3.28)
project(vtr-audio-output VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME audio-output KIND portable HEADER_ONLY DEPS core time)
vtr_test(NAME audio_output_test SOURCES tests/audio_output_test.cpp DEPS audio-output)
vtr_benchmark(NAME audio_output_bench SOURCES benchmarks/audio_output_bench.cpp DEPS audio-output)
vtr_example(NAME audio_output_first SOURCES examples/audio_output_first.cpp DEPS audio-output
  OUTPUT examples/audio_output_first.out)
vtr_example(NAME audio_output_missing SOURCES examples/audio_output_missing.cpp DEPS audio-output
  OUTPUT examples/audio_output_missing.out)
