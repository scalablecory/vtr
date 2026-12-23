cmake_minimum_required(VERSION 3.28)
project(vtr-sd VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# SD memory cards (phase 13b, decision 0080): the protocol's commands and registers, the
# host-controller concept, and the card as an io::block_device. Header-only; the
# controllers are drivers (hal/sdhci).
vtr_library(NAME sd KIND portable HEADER_ONLY DEPS core buffer coro time async-io)
vtr_test(NAME sd_test SOURCES tests/sd_test.cpp tests/sd_high_speed_test.cpp
  tests/sd_exchange_test.cpp DEPS sd executor pools simulation)
vtr_test(NAME sd_volume_test SOURCES tests/sd_volume_test.cpp
  DEPS sd executor pools simulation block fat)
vtr_fuzz(NAME sd_response_fuzz SOURCES fuzz/response_fuzz.cpp DEPS sd executor pools simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME sd_bench SOURCES benchmarks/sd_bench.cpp DEPS sd executor pools simulation)
vtr_example(NAME sd_example SOURCES examples/sd_example.cpp DEPS sd executor pools simulation
  RUN FOOTPRINT sd)
