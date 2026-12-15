cmake_minimum_required(VERSION 3.28)
project(vtr-json VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The pointer formatter is an object of its own, so a program links it only if it calls
# it (the reader and writer are templates in the headers; numbers convert in `charconv`).
vtr_library(NAME json KIND portable DEPS core charconv SOURCES src/pointer.cpp)
vtr_test(NAME json_number_test SOURCES tests/json_number_test.cpp DEPS json)
vtr_test(NAME json_reader_test SOURCES tests/json_reader_test.cpp DEPS json)
vtr_test(NAME json_conformance_test SOURCES tests/json_conformance_test.cpp DEPS json)
vtr_test(NAME json_writer_test SOURCES tests/json_writer_test.cpp DEPS json)
vtr_test(NAME json_fields_test SOURCES tests/json_fields_test.cpp DEPS json)
vtr_test(NAME json_fuzz_check_test SOURCES tests/json_fuzz_check_test.cpp DEPS json)
vtr_fuzz(NAME json_read_fuzz SOURCES fuzz/read_fuzz.cpp DEPS json
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/read_corpus)
vtr_benchmark(NAME json_bench SOURCES benchmarks/json_bench.cpp DEPS json)
vtr_example(NAME json_example SOURCES examples/json_example.cpp DEPS json RUN FOOTPRINT json)
