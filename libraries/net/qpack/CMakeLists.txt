cmake_minimum_required(VERSION 3.28)
project(vtr-qpack VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Decision 0125: QPACK (RFC 9204), sans-I/O over caller storage, over field-coding.
vtr_library(NAME qpack KIND portable DEPS core field-coding
  SOURCES src/table.cpp src/decoder.cpp src/encoder.cpp)
vtr_test(NAME qpack_test SOURCES tests/qpack_test.cpp DEPS qpack)
vtr_test(NAME qpack_qifs_test SOURCES tests/qpack_qifs_test.cpp DEPS qpack)
if(TARGET qpack_qifs_test)
  # The whole qifs corpus when it is installed (decision 0125 item 12), else the vendored
  # NetBSD encodings and error files.
  set(corpus "${CMAKE_CURRENT_SOURCE_DIR}/tests/qifs")
  if(EXISTS "$ENV{HOME}/.local/opt/qifs/encoded/qpack-05")
    set(corpus "$ENV{HOME}/.local/opt/qifs")
  endif()
  target_compile_definitions(qpack_qifs_test PRIVATE VTR_QIFS_CORPUS="${corpus}")
endif()
vtr_fuzz(NAME qpack_fuzz SOURCES fuzz/qpack_fuzz.cpp DEPS qpack
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME qpack_bench SOURCES benchmarks/qpack_bench.cpp DEPS qpack)
vtr_example(NAME qpack_example SOURCES examples/qpack_example.cpp DEPS qpack
  RUN FOOTPRINT qpack)
