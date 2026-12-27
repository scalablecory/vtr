cmake_minimum_required(VERSION 3.28)
project(vtr-wav VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME wav KIND portable HEADER_ONLY DEPS core audio-sample signal-resample)
vtr_test(NAME wav_test SOURCES tests/test.cpp DEPS wav)
vtr_test(NAME wav_blocks_test SOURCES tests/wav_blocks_test.cpp DEPS wav)
vtr_test(NAME wav_file_test SOURCES tests/wav_file_test.cpp DEPS wav)
vtr_benchmark(NAME wav_bench SOURCES benchmarks/bench.cpp DEPS wav)
vtr_example(NAME wav_chime SOURCES examples/wav_chime.cpp DEPS wav
  OUTPUT examples/wav_chime.out FOOTPRINT wav)
vtr_example(NAME wav_fade SOURCES examples/wav_fade.cpp DEPS wav
  OUTPUT examples/wav_fade.out DRIVER examples/wav_fade.py)
vtr_example(NAME wav_picture SOURCES examples/wav_picture.cpp OUTPUT examples/wav_picture.svg)
vtr_example(NAME wav_record SOURCES examples/wav_record.cpp DEPS wav
  OUTPUT examples/wav_record.out)
# The meter reads what the recorder wrote, in the directory both tests run in.
vtr_example(NAME wav_meter SOURCES examples/wav_meter.cpp DEPS wav
  OUTPUT examples/wav_meter.out ARGS take.wav)
vtr_example(NAME wav_odd_files SOURCES examples/wav_meter.cpp DEPS wav
  OUTPUT examples/wav_odd_files.out DRIVER examples/wav_odd_files.py)
vtr_example(NAME wav_flash SOURCES examples/wav_flash.cpp DEPS wav OUTPUT examples/wav_flash.out)
if(TEST wav_meter_runs)
  set_tests_properties(wav_record_runs PROPERTIES FIXTURES_SETUP wav_take)
  set_tests_properties(wav_meter_runs PROPERTIES FIXTURES_REQUIRED wav_take)
endif()
vtr_fuzz(NAME wav_fuzz SOURCES fuzz/fuzz.cpp DEPS wav CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
