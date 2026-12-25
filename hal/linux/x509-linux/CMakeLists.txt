cmake_minimum_required(VERSION 3.28)
project(vtr-x509-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME x509-linux KIND hosted DEPS core x509 SOURCES src/system_anchors.cpp)
vtr_test(NAME x509_linux_test SOURCES tests/x509_linux_test.cpp DEPS x509-linux)
vtr_benchmark(NAME x509_linux_bench SOURCES benchmarks/x509_linux_bench.cpp DEPS x509-linux)
vtr_example(NAME x509_linux_first SOURCES examples/x509_linux_first.cpp DEPS x509-linux
  OUTPUT examples/x509_linux_first.out FOOTPRINT x509-linux)
