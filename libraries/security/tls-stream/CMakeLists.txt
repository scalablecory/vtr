cmake_minimum_required(VERSION 3.28)
project(vtr-tls-stream VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME tls-stream KIND portable HEADER_ONLY
  DEPS core allocators coro async-io buffer crypto tls)
vtr_test(NAME tls_stream_abandoned_test SOURCES tests/tls_stream_abandoned_test.cpp
  DEPS tls-stream random)
if(TARGET tls_stream_abandoned_test)
  target_include_directories(tls_stream_abandoned_test PRIVATE
    ${VTR_ROOT}/libraries/security/tls/examples)
endif()
vtr_test(NAME tls_stream_resting_test SOURCES tests/tls_stream_resting_test.cpp
  DEPS tls-stream random pools)
if(TARGET tls_stream_resting_test)
  target_include_directories(tls_stream_resting_test PRIVATE
    ${VTR_ROOT}/libraries/security/tls/examples)
endif()
vtr_test(NAME tls_stream_test SOURCES tests/stream_test.cpp DEPS tls-stream random pools simulation
  TIMEOUT 600)
if(TARGET tls_stream_test)
  target_include_directories(tls_stream_test PRIVATE ${VTR_ROOT}/libraries/security/tls/examples)
endif()
vtr_test(NAME tls_stream_leases_test SOURCES tests/stream_test.cpp
  DEPS tls-stream random pools simulation TIMEOUT 600)
if(TARGET tls_stream_leases_test)
  target_compile_definitions(tls_stream_leases_test PRIVATE VTR_TLS_READS_LEASES)
  target_include_directories(tls_stream_leases_test PRIVATE
    ${VTR_ROOT}/libraries/security/tls/examples)
endif()
vtr_test(NAME tls_stream_receive_test SOURCES tests/tls_stream_receive_test.cpp
  DEPS tls-stream random pools simulation)
if(TARGET tls_stream_receive_test)
  target_include_directories(tls_stream_receive_test PRIVATE
    ${VTR_ROOT}/libraries/security/tls/examples)
endif()
vtr_test(NAME tls_stream_endings_test SOURCES tests/tls_stream_endings_test.cpp
  DEPS tls-stream random pools simulation netstack executor)
if(TARGET tls_stream_endings_test)
  target_include_directories(tls_stream_endings_test PRIVATE
    ${VTR_ROOT}/libraries/security/tls/examples)
endif()
vtr_test(NAME tls_stream_records_test SOURCES tests/tls_stream_records_test.cpp DEPS tls-stream)
vtr_test(NAME tls_stream_levels_test SOURCES tests/tls_stream_levels_test.cpp
  DEPS tls-stream random simulation)
if(TARGET tls_stream_levels_test)
  target_include_directories(tls_stream_levels_test PRIVATE
    ${VTR_ROOT}/libraries/security/tls/examples)
endif()
vtr_example(NAME tls_stream_example SOURCES examples/stream_example.cpp
  DEPS tls-stream random simulation OUTPUT examples/stream_example.out FOOTPRINT tls-stream)
vtr_example(NAME tls_first SOURCES examples/tls_first.cpp examples/tls_peers.py
  DEPS tls-stream uring executor random-linux x509
  OUTPUT examples/tls_first.out DRIVER examples/tls_peers.py)
vtr_benchmark(NAME tls_stream_bench SOURCES benchmarks/tls_stream_bench.cpp
  DEPS tls-stream random simulation)
foreach(t tls_stream_example tls_stream_bench)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${VTR_ROOT}/libraries/security/tls/examples
      ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()
