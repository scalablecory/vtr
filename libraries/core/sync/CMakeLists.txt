cmake_minimum_required(VERSION 3.28)
project(vtr-sync VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME sync KIND portable HEADER_ONLY DEPS executor)
vtr_test(NAME sync_test SOURCES tests/sync_test.cpp DEPS sync simulation)
vtr_test(NAME sync_rings_test SOURCES tests/rings_test.cpp DEPS sync TIMEOUT 60)
if(TARGET sync_rings_test)
  # The model checker (tests/model.hpp) replays over a hundred thousand schedules, each
  # step a fiber switch: optimized in every preset, debug included (the code under test
  # is header-only and compiled here too). 7 s on linux-gcc, 15 s on linux-asan
  # (2026-12-12); with OS threads instead of fibers it took 126 to 1229 s, following the
  # machine's load.
  target_compile_options(sync_rings_test PRIVATE -O2)
endif()
vtr_example(NAME sync_example SOURCES examples/sync_example.cpp DEPS sync RUN FOOTPRINT sync)
vtr_benchmark(NAME sync_bench SOURCES benchmarks/sync_bench.cpp DEPS sync)
