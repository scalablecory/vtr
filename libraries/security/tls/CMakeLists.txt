cmake_minimum_required(VERSION 3.28)
project(vtr-tls VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME tls KIND portable DEPS core crypto x509 SOURCES src/record.cpp src/handshake.cpp)
foreach(t key_schedule record handshake connection)
  # The state machines' tests run handshakes with every combination of suite, group and
  # scheme in a debug build: generous on a loaded machine.
  vtr_test(NAME tls_${t}_test SOURCES tests/${t}_test.cpp DEPS tls random TIMEOUT 600)
  if(TARGET tls_${t}_test)
    target_compile_definitions(tls_${t}_test PRIVATE
      VTR_TLS_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors")
  endif()
endforeach()
vtr_fuzz(NAME tls_record_fuzz SOURCES fuzz/record_fuzz.cpp DEPS tls CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/record_corpus)
vtr_fuzz(NAME tls_handshake_fuzz SOURCES fuzz/handshake_fuzz.cpp DEPS tls CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/handshake_corpus)
vtr_benchmark(NAME tls_bench SOURCES benchmarks/tls_bench.cpp DEPS tls)
vtr_example(NAME tls_example SOURCES examples/records.cpp DEPS tls RUN FOOTPRINT tls)
