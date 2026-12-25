cmake_minimum_required(VERSION 3.28)
project(vtr-dns-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dns-linux KIND hosted
  DEPS core random allocators coro time async-io pools executor dns uring
  SOURCES src/system_resolver.cpp)
vtr_test(NAME dns_linux_test SOURCES tests/dns_linux_test.cpp DEPS dns-linux)
vtr_benchmark(NAME dns_linux_bench SOURCES benchmarks/dns_linux_bench.cpp
  DEPS dns-linux random-linux)
