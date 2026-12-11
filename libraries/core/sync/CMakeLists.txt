cmake_minimum_required(VERSION 3.28)
project(vtr-sync VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME sync KIND portable HEADER_ONLY DEPS executor)
vtr_test(NAME sync_test SOURCES tests/sync_test.cpp DEPS sync simulation)
vtr_test(NAME sync_rings_test SOURCES tests/rings_test.cpp DEPS sync TIMEOUT 600)
if(TARGET sync_rings_test)
  # The model checker (tests/model.hpp) hands each step between OS threads and replays
  # hundreds of thousands of schedules: the wake-flag case took over 900 s at -O0 and 17 s
  # at -O2 (2026-12-11, load 10 to 20). Optimized in every preset, debug included, so the
  # case fits its timeout; the code under test is header-only and compiled here too.
  target_compile_options(sync_rings_test PRIVATE -O2)
endif()
vtr_example(NAME sync_example SOURCES examples/sync_example.cpp DEPS sync RUN FOOTPRINT sync)
vtr_benchmark(NAME sync_bench SOURCES benchmarks/sync_bench.cpp DEPS sync)
