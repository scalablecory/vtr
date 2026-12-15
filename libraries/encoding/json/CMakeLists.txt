cmake_minimum_required(VERSION 3.28)
project(vtr-json VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# One object per conversion, so a program links the double code or the pointer formatter
# only if it calls them (the reader and writer are templates in the headers).
vtr_library(NAME json KIND portable DEPS core
  SOURCES src/decimal.cpp src/to_double.cpp src/format_double.cpp src/pointer.cpp)
vtr_test(NAME json_number_test SOURCES tests/json_number_test.cpp DEPS json)
vtr_test(NAME json_reader_test SOURCES tests/json_reader_test.cpp DEPS json)
vtr_test(NAME json_conformance_test SOURCES tests/json_conformance_test.cpp DEPS json)
vtr_test(NAME json_writer_test SOURCES tests/json_writer_test.cpp DEPS json)
vtr_fuzz(NAME json_read_fuzz SOURCES fuzz/read_fuzz.cpp DEPS json
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/read_corpus)
vtr_fuzz(NAME json_number_fuzz SOURCES fuzz/number_fuzz.cpp DEPS json
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/number_corpus)
vtr_benchmark(NAME json_bench SOURCES benchmarks/json_bench.cpp DEPS json)
vtr_example(NAME json_example SOURCES examples/json_example.cpp DEPS json RUN FOOTPRINT json)
