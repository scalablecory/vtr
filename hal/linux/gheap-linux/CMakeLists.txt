cmake_minimum_required(VERSION 3.28)
project(vtr-gheap-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME gheap-linux KIND hosted HEADER_ONLY
  DEPS core allocators allocators-hosted gheap random-linux)
vtr_test(NAME gheap_linux_test SOURCES tests/gheap_linux_test.cpp DEPS gheap-linux)
vtr_example(NAME gheap_linux_example SOURCES examples/gheap_linux_example.cpp DEPS gheap-linux
  RUN FOOTPRINT gheap-linux)
vtr_benchmark(NAME gheap_linux_bench SOURCES benchmarks/gheap_linux_bench.cpp DEPS gheap-linux)
# Beside the C library's malloc and the allocators installed here, which it finds at run time.
vtr_benchmark(NAME gheap_compare SOURCES benchmarks/gheap_compare.cpp DEPS gheap-linux)
