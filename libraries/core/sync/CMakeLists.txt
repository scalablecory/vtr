cmake_minimum_required(VERSION 3.28)
project(vtr-sync VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME sync KIND portable HEADER_ONLY DEPS executor)
vtr_test(NAME sync_test SOURCES tests/sync_test.cpp DEPS sync simulation)
# Three shards (sync_rings_test_1 to _3), so that the model's two largest searches (mpsc
# and the wake flag) run in different tests: under TSan the whole binary took over a
# minute at load 16 (2026-12-13).
vtr_test(NAME sync_rings_test SOURCES tests/rings_test.cpp DEPS sync TIMEOUT 60 SHARDS 3)
if(TARGET sync_rings_test)
  # The model checker (vtr/sync/testing/model.hpp) replays over a hundred thousand
  # schedules, each step a fiber switch: optimized in every preset, debug included (the
  # code under test is header-only and compiled here too). 7 s on linux-gcc, 15 s on
  # linux-asan.
  target_compile_options(sync_rings_test PRIVATE -O2)
endif()
# The model checker itself: that it finds what it is there to find.
vtr_test(NAME sync_model_test SOURCES tests/sync_model_test.cpp DEPS sync)
vtr_example(NAME sync_example SOURCES examples/sync_example.cpp DEPS sync RUN FOOTPRINT sync)
vtr_benchmark(NAME sync_bench SOURCES benchmarks/sync_bench.cpp DEPS sync)
