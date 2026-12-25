cmake_minimum_required(VERSION 3.28)
project(vtr-buffer VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME buffer KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME buffer_test SOURCES tests/buffer_test.cpp DEPS buffer)
vtr_test(NAME buffer_line_reader_test SOURCES tests/buffer_line_reader_test.cpp DEPS buffer)
vtr_fuzz(NAME buffer_line_reader_fuzz SOURCES fuzz/line_reader_fuzz.cpp DEPS buffer
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/line_corpus)
vtr_benchmark(NAME buffer_bench SOURCES benchmarks/buffer_bench.cpp DEPS buffer)
vtr_example(NAME buffer_example SOURCES examples/buffer_example.cpp DEPS buffer
  OUTPUT examples/buffer_example.out)
vtr_example(NAME buffer_camera SOURCES examples/buffer_camera.cpp DEPS buffer
  OUTPUT examples/buffer_camera.out FOOTPRINT buffer)
vtr_example(NAME buffer_chat SOURCES examples/buffer_chat.cpp DEPS buffer
  OUTPUT examples/buffer_chat.out)
vtr_example(NAME buffer_lines SOURCES examples/buffer_lines.cpp DEPS buffer
  OUTPUT examples/buffer_lines.out)
vtr_example(NAME buffer_photo SOURCES examples/buffer_photo.cpp examples/photo.hpp
  DEPS buffer OUTPUT examples/buffer_photo.out)
vtr_example(NAME buffer_photo_test SOURCES examples/buffer_photo_test.cpp examples/photo.hpp
  DEPS buffer OUTPUT examples/buffer_photo_test.out)
