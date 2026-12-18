cmake_minimum_required(VERSION 3.28)
project(vtr-parse VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The kernel helpers and the seam iterator are templates in the headers; the kernels are
# their protocols' (http's request head).
vtr_library(NAME parse KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME parse_seam_test SOURCES tests/parse_seam_test.cpp DEPS parse)
vtr_benchmark(NAME parse_bench SOURCES benchmarks/parse_bench.cpp DEPS parse)
vtr_example(NAME parse_example SOURCES examples/lines.cpp DEPS parse RUN FOOTPRINT parse)
