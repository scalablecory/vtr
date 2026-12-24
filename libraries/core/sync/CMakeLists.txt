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
  # The model checker (vtr/testing/model.hpp) replays over a hundred thousand
  # schedules, each step a fiber switch: optimized in every preset, debug included (the
  # code under test is header-only and compiled here too). 7 s on linux-gcc, 15 s on
  # linux-asan.
  target_compile_options(sync_rings_test PRIVATE -O2)
endif()
# The model checker itself: that it finds what it is there to find.
vtr_test(NAME sync_model_test SOURCES tests/sync_model_test.cpp DEPS sync)
# The examples run on the simulator's clock, so that their times are the same in each run.
vtr_example(NAME sync_example SOURCES examples/sync_example.cpp DEPS sync simulation
  OUTPUT examples/sync_example.out)
vtr_example(NAME sync_scanner SOURCES examples/sync_scanner.cpp DEPS sync simulation
  OUTPUT examples/sync_scanner.out)
vtr_example(NAME sync_printer SOURCES examples/sync_printer.cpp examples/printer.hpp
  DEPS sync simulation OUTPUT examples/sync_printer.out)
vtr_example(NAME sync_printer_test SOURCES examples/sync_printer_test.cpp
  DEPS sync simulation OUTPUT examples/sync_printer_test.out)
vtr_example(NAME sync_phone SOURCES examples/sync_phone.cpp DEPS sync simulation
  OUTPUT examples/sync_phone.out FOOTPRINT sync)
vtr_example(NAME sync_levels SOURCES examples/sync_levels.cpp DEPS sync
  OUTPUT examples/sync_levels.out)
vtr_benchmark(NAME sync_bench SOURCES benchmarks/sync_bench.cpp DEPS sync)
