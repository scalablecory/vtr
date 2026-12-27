cmake_minimum_required(VERSION 3.28)
project(vtr-iphelper VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME iphelper KIND hosted DEPS core async-io SOURCES src/network.cpp)
target_link_libraries(vtr_iphelper PUBLIC iphlpapi advapi32)
vtr_test(NAME iphelper_test SOURCES tests/iphelper_test.cpp DEPS iphelper iocp)
vtr_test(NAME iphelper_names_test SOURCES tests/iphelper_names_test.cpp DEPS iphelper iocp)
vtr_example(NAME iphelper_first SOURCES examples/iphelper_first.cpp DEPS iphelper
  OUTPUT examples/iphelper_first.out)
vtr_example(NAME iphelper_event SOURCES examples/iphelper_event.cpp DEPS iphelper
  OUTPUT examples/iphelper_event.out)
vtr_example(NAME iphelper_watch SOURCES examples/iphelper_watch.cpp DEPS iphelper iocp executor
  OUTPUT examples/iphelper_watch.out)
vtr_benchmark(NAME iphelper_bench SOURCES benchmarks/iphelper_bench.cpp DEPS iphelper)
