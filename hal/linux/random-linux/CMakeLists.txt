cmake_minimum_required(VERSION 3.28)
project(vtr-random-linux VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME random-linux KIND hosted HEADER_ONLY DEPS random)
vtr_test(NAME random_linux_test SOURCES tests/getrandom_test.cpp DEPS random-linux)
vtr_example(NAME getrandom_example SOURCES examples/getrandom_example.cpp DEPS random-linux
  OUTPUT examples/getrandom_example.out FOOTPRINT random-linux)
vtr_benchmark(NAME getrandom_bench SOURCES benchmarks/getrandom_bench.cpp DEPS random-linux)
