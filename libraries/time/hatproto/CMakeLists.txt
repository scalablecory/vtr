cmake_minimum_required(VERSION 3.28)
project(vtr-hatproto VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME hatproto KIND portable HEADER_ONLY DEPS core charconv nmea timebase)
vtr_test(NAME hatproto_test SOURCES tests/hatproto_test.cpp DEPS hatproto)
vtr_test(NAME hatproto_words_test SOURCES tests/hatproto_words_test.cpp DEPS hatproto)
vtr_fuzz(NAME hatproto_text_fuzz SOURCES fuzz/text_fuzz.cpp DEPS hatproto
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/text_corpus)
vtr_fuzz(NAME hatproto_frame_fuzz SOURCES fuzz/frame_fuzz.cpp DEPS hatproto
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/frame_corpus)
vtr_fuzz(NAME hatproto_command_fuzz SOURCES fuzz/command_fuzz.cpp DEPS hatproto
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/command_corpus)
vtr_benchmark(NAME hatproto_bench SOURCES benchmarks/hatproto_bench.cpp DEPS hatproto)
vtr_example(NAME hatproto_read SOURCES examples/hatproto_read.cpp DEPS hatproto
  OUTPUT examples/hatproto_read.out FOOTPRINT hatproto)
# The driver plays the recording named in ARGS into the program.
vtr_example(NAME hatproto_watch SOURCES examples/hatproto_watch.cpp DEPS hatproto
  OUTPUT examples/hatproto_watch.out DRIVER examples/hatproto_play.py ARGS watch.txt)
vtr_example(NAME hatproto_say SOURCES examples/hatproto_say.cpp DEPS hatproto
  OUTPUT examples/hatproto_say.out DRIVER examples/hatproto_say.py)
vtr_example(NAME hatproto_command SOURCES examples/hatproto_command.cpp DEPS hatproto
  OUTPUT examples/hatproto_command.out)
vtr_example(NAME hatproto_noise SOURCES examples/hatproto_noise.cpp DEPS hatproto
  OUTPUT examples/hatproto_noise.out)
