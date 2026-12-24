cmake_minimum_required(VERSION 3.28)
project(vtr-dhcp VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dhcp KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools)
vtr_test(NAME dhcp_test SOURCES tests/dhcp_test.cpp tests/dhcp_readdress_test.cpp
         tests/dhcp_lease_times_test.cpp tests/dhcp_refusal_test.cpp DEPS dhcp netstack executor simulation TIMEOUT 300)
vtr_fuzz(NAME dhcp_message_fuzz SOURCES fuzz/message_fuzz.cpp DEPS dhcp CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME dhcp_example SOURCES examples/dhcp_example.cpp DEPS dhcp RUN FOOTPRINT dhcp)
vtr_benchmark(NAME dhcp_bench SOURCES benchmarks/dhcp_bench.cpp DEPS dhcp)
