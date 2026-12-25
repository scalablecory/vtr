cmake_minimum_required(VERSION 3.28)
project(vtr-field-coding VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Decision 0125 item 1: HPACK's and QPACK's prefix integers, string literals and Huffman code.
vtr_library(NAME field-coding KIND portable DEPS core SOURCES src/huffman.cpp)
vtr_test(NAME field_coding_test SOURCES tests/field_coding_test.cpp DEPS field-coding)
vtr_test(NAME field_coding_writer_test SOURCES tests/field_coding_writer_test.cpp DEPS field-coding)
vtr_fuzz(NAME field_coding_huffman_fuzz SOURCES fuzz/huffman_fuzz.cpp DEPS field-coding
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME field_coding_bench SOURCES benchmarks/field_coding_bench.cpp DEPS field-coding)
vtr_example(NAME field_coding_first SOURCES examples/field_coding_first.cpp DEPS field-coding
  OUTPUT examples/field_coding_first.out FOOTPRINT field-coding)
vtr_example(NAME field_coding_write SOURCES examples/field_coding_write.cpp DEPS field-coding
  OUTPUT examples/field_coding_write.out)
