cmake_minimum_required(VERSION 3.28)
project(vtr-gheap-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME gheap-windows KIND hosted
  DEPS core allocators allocators-windows gheap random-windows SOURCES src/windows_heap.cpp)
vtr_test(NAME gheap_windows_test SOURCES tests/gheap_windows_test.cpp DEPS gheap-windows)
vtr_example(NAME gheap_windows_burst SOURCES examples/gheap_windows_burst.cpp DEPS gheap-windows
  OUTPUT examples/gheap_windows_burst.out)
vtr_benchmark(NAME gheap_windows_bench SOURCES benchmarks/gheap_windows_bench.cpp
  DEPS gheap-windows)
