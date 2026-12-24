cmake_minimum_required(VERSION 3.28)
project(vtr-parse VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The kernel helpers and the seam iterator are templates in the headers; the kernels are
# their protocols' (http's request head).
vtr_library(NAME parse KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME parse_seam_test SOURCES tests/parse_seam_test.cpp DEPS parse)
vtr_test(NAME parse_cuts_test SOURCES tests/parse_cuts_test.cpp DEPS parse)
vtr_test(NAME parse_feeder_test SOURCES tests/parse_feeder_test.cpp DEPS parse)
vtr_fuzz(NAME parse_seam_fuzz SOURCES fuzz/seam_fuzz.cpp DEPS parse
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME parse_bench SOURCES benchmarks/parse_bench.cpp DEPS parse)
vtr_example(NAME parse_first SOURCES examples/parse_first.cpp examples/mail_text.hpp DEPS parse
  OUTPUT examples/parse_first.out FOOTPRINT parse)
vtr_example(NAME parse_check SOURCES examples/parse_check.cpp DEPS parse
  OUTPUT examples/parse_check.out)
if(NOT WIN32) # read(2)
  vtr_example(NAME parse_stream SOURCES examples/parse_stream.cpp DEPS parse
    OUTPUT examples/parse_stream.out DRIVER examples/parse_stream.py)
endif()
