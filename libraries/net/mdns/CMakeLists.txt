cmake_minimum_required(VERSION 3.28)
project(vtr-mdns VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME mdns KIND portable HEADER_ONLY DEPS core dns random allocators coro time async-io pools
  charconv)
vtr_test(NAME mdns_test SOURCES tests/mdns_test.cpp tests/mdns_codec_test.cpp DEPS mdns netstack executor simulation TIMEOUT 300)
vtr_test(NAME mdns6_test SOURCES tests/mdns6_test.cpp DEPS mdns netstack executor simulation TIMEOUT 300)
vtr_test(NAME mdns_sd_test SOURCES tests/mdns_sd_test.cpp DEPS mdns netstack executor simulation TIMEOUT 300)
# The responder's message handling (review P9A-13): run() over a socket stub fed the input.
vtr_fuzz(NAME mdns_responder_fuzz SOURCES fuzz/responder_fuzz.cpp DEPS mdns
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME mdns_bench SOURCES benchmarks/mdns_bench.cpp DEPS mdns)
vtr_example(NAME mdns_example SOURCES examples/mdns_example.cpp DEPS mdns RUN FOOTPRINT mdns)
