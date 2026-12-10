cmake_minimum_required(VERSION 3.28)
project(vtr-ntp VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ntp KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools timebase)
vtr_test(NAME ntp_test SOURCES tests/ntp_test.cpp DEPS ntp executor simulation TIMEOUT 300)
vtr_fuzz(NAME ntp_packet_fuzz SOURCES fuzz/packet_fuzz.cpp DEPS ntp CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME ntp_example SOURCES examples/ntp_example.cpp DEPS ntp RUN FOOTPRINT ntp)
vtr_benchmark(NAME ntp_bench SOURCES benchmarks/ntp_bench.cpp DEPS ntp)
