cmake_minimum_required(VERSION 3.28)
project(vtr-dns VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dns KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools)
vtr_test(NAME dns_test SOURCES tests/dns_test.cpp DEPS dns netstack executor simulation TIMEOUT 300)
vtr_test(NAME dns_connect_test SOURCES tests/dns_connect_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_connect_dual_test SOURCES tests/dns_connect_dual_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_resolv_conf_test SOURCES tests/dns_resolv_conf_test.cpp DEPS dns)
vtr_test(NAME dns_happy_eyeballs_test SOURCES tests/dns_happy_eyeballs_test.cpp DEPS dns)
vtr_fuzz(NAME dns_message_fuzz SOURCES fuzz/message_fuzz.cpp DEPS dns CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME dns_resolv_conf_fuzz SOURCES fuzz/resolv_conf_fuzz.cpp DEPS dns
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/resolv_conf_corpus)
vtr_example(NAME dns_example SOURCES examples/dns_example.cpp DEPS dns RUN FOOTPRINT dns)
vtr_benchmark(NAME dns_bench SOURCES benchmarks/dns_bench.cpp DEPS dns)
