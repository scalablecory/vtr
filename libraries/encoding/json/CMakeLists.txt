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
