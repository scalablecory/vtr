cmake_minimum_required(VERSION 3.28)
project(vtr-sync VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME sync KIND portable HEADER_ONLY DEPS executor)
vtr_test(NAME sync_test SOURCES tests/sync_test.cpp DEPS sync simulation)
vtr_test(NAME sync_rings_test SOURCES tests/rings_test.cpp DEPS sync TIMEOUT 3600)
if(TARGET sync_rings_test)
  # The model checker (tests/model.hpp) hands each step between OS threads and replays
  # hundreds of thousands of schedules: the wake-flag case took over 900 s at -O0 and 17 s
  # at -O2 (2026-12-11, load 10 to 20). Optimized in every preset, debug included, so the
  # case fits its timeout; the code under test is header-only and compiled here too.
  target_compile_options(sync_rings_test PRIVATE -O2)
  # Each schedule starts its model threads afresh, so the run is bound by thread creation
  # and handoff latency: 131 s alone under ASan, over 600 s beside ci.sh's parallel tests.
  # It runs alone, with room for a loaded machine: five linux-clang runs at load 14 to 30
  # took 136 to 1229 s (2026-12-11).
  set_tests_properties(sync_rings_test PROPERTIES RUN_SERIAL TRUE)
endif()
vtr_example(NAME sync_example SOURCES examples/sync_example.cpp DEPS sync RUN FOOTPRINT sync)
vtr_benchmark(NAME sync_bench SOURCES benchmarks/sync_bench.cpp DEPS sync)
