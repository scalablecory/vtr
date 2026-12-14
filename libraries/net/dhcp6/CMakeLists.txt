cmake_minimum_required(VERSION 3.28)
project(vtr-dhcp6 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dhcp6 KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools)
vtr_test(NAME dhcp6_test SOURCES tests/dhcp6_test.cpp DEPS dhcp6 netstack executor simulation TIMEOUT 300)
vtr_fuzz(NAME dhcp6_message_fuzz SOURCES fuzz/message_fuzz.cpp DEPS dhcp6 CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME dhcp6_example SOURCES examples/dhcp6_example.cpp DEPS dhcp6 RUN FOOTPRINT dhcp6)
vtr_benchmark(NAME dhcp6_bench SOURCES benchmarks/dhcp6_bench.cpp DEPS dhcp6)
