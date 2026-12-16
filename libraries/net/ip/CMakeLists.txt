cmake_minimum_required(VERSION 3.28)
project(vtr-ip VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ip KIND portable HEADER_ONLY DEPS core async-io)
vtr_test(NAME ip_test SOURCES tests/ip_test.cpp DEPS ip)
vtr_test(NAME ipv6_test SOURCES tests/ipv6_test.cpp DEPS ip)
vtr_test(NAME ip_igmp_test SOURCES tests/ip_igmp_test.cpp DEPS ip)
vtr_fuzz(NAME igmp_query_fuzz SOURCES fuzz/igmp_fuzz.cpp DEPS ip
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/igmp_corpus)
vtr_fuzz(NAME ipv6_packet_fuzz SOURCES fuzz/ipv6_fuzz.cpp DEPS ip
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/ipv6_corpus)
vtr_example(NAME ip_example SOURCES examples/ip_example.cpp DEPS ip RUN FOOTPRINT ip)
vtr_benchmark(NAME ip_bench SOURCES benchmarks/ip_bench.cpp DEPS ip)
vtr_fuzz(NAME ip_checksum_fuzz SOURCES fuzz/checksum_fuzz.cpp DEPS ip CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/checksum_corpus)
