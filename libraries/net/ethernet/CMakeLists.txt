cmake_minimum_required(VERSION 3.28)
project(vtr-ethernet VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ethernet KIND portable HEADER_ONLY DEPS core time async-io)
vtr_test(NAME ethernet_test SOURCES tests/ethernet_test.cpp DEPS ethernet)
# The usage guide's programs (USAGE.md), their output checked.
vtr_example(NAME ethernet_who_has SOURCES examples/ethernet_who_has.cpp DEPS ethernet
  FOOTPRINT ethernet OUTPUT examples/ethernet_who_has.out)
vtr_example(NAME ethernet_send SOURCES examples/ethernet_send.cpp DEPS ethernet ip
  OUTPUT examples/ethernet_send.out)
vtr_example(NAME ethernet_watch SOURCES examples/ethernet_watch.cpp DEPS ethernet
  OUTPUT examples/ethernet_watch.out)
vtr_benchmark(NAME ethernet_bench SOURCES benchmarks/ethernet_bench.cpp DEPS ethernet)
