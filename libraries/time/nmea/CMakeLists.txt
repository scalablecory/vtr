cmake_minimum_required(VERSION 3.28)
project(vtr-nmea VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME nmea KIND portable HEADER_ONLY DEPS charconv)
vtr_test(NAME nmea_test SOURCES tests/framer_test.cpp tests/fields_test.cpp
         tests/sentences_test.cpp tests/pstm_writer_test.cpp DEPS nmea)
vtr_fuzz(NAME nmea_stream_fuzz SOURCES fuzz/stream_fuzz.cpp DEPS nmea
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME nmea_bench SOURCES benchmarks/nmea_bench.cpp DEPS nmea)
vtr_example(NAME nmea_example SOURCES examples/nmea_example.cpp DEPS nmea RUN FOOTPRINT nmea)
