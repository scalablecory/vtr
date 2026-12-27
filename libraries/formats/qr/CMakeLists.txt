cmake_minimum_required(VERSION 3.28)
project(vtr-qr VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Header-only: everything is constexpr, so a fixed text's symbol is built at compile time.
vtr_library(NAME qr KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME qr_test SOURCES tests/qr_test.cpp DEPS qr)
vtr_test(NAME qr_vectors_test SOURCES tests/qr_vectors_test.cpp DEPS qr)
vtr_fuzz(NAME qr_encode_fuzz SOURCES fuzz/encode_fuzz.cpp DEPS qr
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME qr_bench SOURCES benchmarks/qr_bench.cpp DEPS qr)
vtr_example(NAME qr_first SOURCES examples/qr_first.cpp DEPS qr
  OUTPUT examples/qr_first.out FOOTPRINT qr)
vtr_example(NAME qr_lease SOURCES examples/qr_lease.cpp DEPS qr
  OUTPUT examples/qr_lease.out)
