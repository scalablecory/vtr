cmake_minimum_required(VERSION 3.28)
project(vtr-audio-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME audio-windows KIND hosted DEPS audio-output SOURCES src/output.cpp)
target_link_libraries(vtr_audio_windows PRIVATE ole32 uuid)

vtr_test(NAME audio_windows_test SOURCES tests/audio_windows_test.cpp DEPS audio-windows)
vtr_benchmark(NAME audio_windows_bench SOURCES benchmarks/audio_windows_bench.cpp
  DEPS audio-windows)
vtr_example(NAME audio_windows_first SOURCES examples/audio_windows_first.cpp
  DEPS audio-windows OUTPUT examples/audio_windows_first.out)
