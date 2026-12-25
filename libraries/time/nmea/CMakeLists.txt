cmake_minimum_required(VERSION 3.28)
project(vtr-nmea VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME nmea KIND portable HEADER_ONLY DEPS charconv core time timebase)
vtr_test(NAME nmea_test SOURCES tests/framer_test.cpp tests/fields_test.cpp
         tests/sentences_test.cpp tests/nmea_more_sentences_test.cpp
         tests/pstm_writer_test.cpp DEPS nmea)
vtr_test(NAME nmea_receiver_test SOURCES tests/nmea_receiver_test.cpp DEPS nmea random)
vtr_test(NAME nmea_gnu_test SOURCES tests/nmea_gnu_test.cpp DEPS nmea)
if(TARGET nmea_gnu_test)
  set_target_properties(nmea_gnu_test PROPERTIES CXX_EXTENSIONS ON)
endif()
vtr_fuzz(NAME nmea_stream_fuzz SOURCES fuzz/stream_fuzz.cpp DEPS nmea
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME nmea_receiver_fuzz SOURCES fuzz/receiver_fuzz.cpp DEPS nmea
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/receiver_corpus)
vtr_benchmark(NAME nmea_bench SOURCES benchmarks/nmea_bench.cpp DEPS nmea)
# The driver plays the recordings named in ARGS into the program.
vtr_example(NAME nmea_where SOURCES examples/nmea_where.cpp DEPS nmea FOOTPRINT nmea
  OUTPUT examples/nmea_where.out DRIVER examples/nmea_play.py ARGS walk.nmea)
vtr_example(NAME nmea_clock SOURCES examples/nmea_clock.cpp DEPS nmea
  OUTPUT examples/nmea_clock.out DRIVER examples/nmea_play.py
  ARGS walk.nmea old_receiver.nmea)
vtr_example(NAME nmea_pulse SOURCES examples/nmea_pulse.cpp DEPS nmea
  OUTPUT examples/nmea_pulse.out)
vtr_example(NAME nmea_sky SOURCES examples/nmea_sky.cpp DEPS nmea
  OUTPUT examples/nmea_sky.svg DRIVER examples/nmea_play.py ARGS sky.nmea)
vtr_example(NAME nmea_speed SOURCES examples/nmea_speed.cpp DEPS nmea
  OUTPUT examples/nmea_speed.out DRIVER examples/nmea_play.py ARGS garmin.nmea)
vtr_example(NAME nmea_check SOURCES examples/nmea_check.cpp DEPS nmea
  OUTPUT examples/nmea_check.out DRIVER examples/nmea_check.py)
vtr_example(NAME nmea_write SOURCES examples/nmea_write.cpp DEPS nmea
  OUTPUT examples/nmea_write.out)
