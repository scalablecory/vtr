cmake_minimum_required(VERSION 3.28)
project(vtr-tcp VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME tcp KIND portable DEPS core time async-io ip SOURCES src/tcp.cpp)
vtr_test(NAME tcp_test SOURCES tests/tcp_test.cpp DEPS tcp)
# The same cases against a build without timestamps (decision 0042): the library's source
# compiled into the test with VTR_TCP_TIMESTAMPS=0, so neither links vtr::tcp.
vtr_test(NAME tcp_test_no_timestamps SOURCES tests/tcp_test.cpp src/tcp.cpp
  DEPS core time async-io ip)
if(TARGET tcp_test_no_timestamps)
  target_include_directories(tcp_test_no_timestamps PRIVATE include)
  target_compile_definitions(tcp_test_no_timestamps PRIVATE VTR_TCP_TIMESTAMPS=0)
endif()
# With SACK but without RACK-TLP: RFC 6675 alone.
vtr_test(NAME tcp_test_no_rack SOURCES tests/tcp_test.cpp src/tcp.cpp
  DEPS core time async-io ip)
if(TARGET tcp_test_no_rack)
  target_include_directories(tcp_test_no_rack PRIVATE include)
  target_compile_definitions(tcp_test_no_rack PRIVATE VTR_TCP_RACK=0)
endif()
# With CUBIC in place of Reno.
vtr_test(NAME tcp_test_cubic SOURCES tests/tcp_test.cpp src/tcp.cpp
  DEPS core time async-io ip)
if(TARGET tcp_test_cubic)
  target_include_directories(tcp_test_cubic PRIVATE include)
  target_compile_definitions(tcp_test_cubic PRIVATE VTR_TCP_CUBIC=1)
endif()
# And without timestamps, SACK, ECN or RACK: the smallest build.
vtr_test(NAME tcp_test_minimal SOURCES tests/tcp_test.cpp src/tcp.cpp
  DEPS core time async-io ip)
if(TARGET tcp_test_minimal)
  target_include_directories(tcp_test_minimal PRIVATE include)
  target_compile_definitions(tcp_test_minimal PRIVATE VTR_TCP_TIMESTAMPS=0 VTR_TCP_SACK=0
    VTR_TCP_ECN=0)
endif()
vtr_fuzz(NAME tcp_connection_fuzz SOURCES fuzz/connection_fuzz.cpp DEPS tcp
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME tcp_bench SOURCES benchmarks/tcp_bench.cpp DEPS tcp)
vtr_example(NAME tcp_example SOURCES examples/tcp_example.cpp DEPS tcp RUN FOOTPRINT tcp)
