cmake_minimum_required(VERSION 3.28)
project(vtr-audio-meter VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio-meter KIND portable HEADER_ONLY
  DEPS core fmath audio-sample signal-filter)
vtr_test(NAME audio_meter_test SOURCES tests/test.cpp DEPS audio-meter)
vtr_test(NAME audio_meter_loudness_test SOURCES tests/audio_meter_loudness_test.cpp
  DEPS audio-meter)
if(CMAKE_CROSSCOMPILING_EMULATOR AND TARGET audio_meter_loudness_test) # within the minute
  target_compile_definitions(audio_meter_loudness_test PRIVATE AUDIO_METER_TESTS_EMULATED)
endif()
vtr_test(NAME audio_meter_peak_test SOURCES tests/audio_meter_peak_test.cpp DEPS audio-meter)
vtr_fuzz(NAME audio_meter_fuzz SOURCES fuzz/audio_meter_fuzz.cpp DEPS audio-meter
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME audio_meter_bench SOURCES benchmarks/bench.cpp DEPS audio-meter)
vtr_example(NAME meter_file SOURCES examples/meter_file.cpp DEPS audio-meter wav
  OUTPUT examples/meter_file.out DRIVER examples/meter_file.py)
vtr_example(NAME meter_faults SOURCES examples/meter_faults.cpp DEPS audio-meter
  OUTPUT examples/meter_faults.out FOOTPRINT audio-meter)
vtr_example(NAME meter_picture SOURCES examples/meter_picture.cpp DEPS audio-meter
  OUTPUT examples/meter_picture.svg)
vtr_example(NAME meter_bars SOURCES examples/meter_bars.cpp DEPS audio-meter
  OUTPUT examples/meter_bars.out)
vtr_example(NAME meter_live SOURCES examples/meter_live.cpp DEPS audio-meter
  OUTPUT examples/meter_live.out)
vtr_example(NAME meter_match SOURCES examples/meter_match.cpp DEPS audio wav
  OUTPUT examples/meter_match.out DRIVER examples/meter_match.py)
vtr_example(NAME meter_refused SOURCES examples/meter_refused.cpp DEPS audio audio-sample
  OUTPUT examples/meter_refused.out)
