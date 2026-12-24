cmake_minimum_required(VERSION 3.28)
project(vtr-fat VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME fat KIND portable HEADER_ONLY DEPS core buffer coro async-io block charconv)
vtr_test(NAME fat_test SOURCES tests/fat_test.cpp DEPS fat block pools)
vtr_test(NAME fat_cache_test SOURCES tests/fat_cache_test.cpp DEPS fat block)
vtr_test(NAME fat_run_test SOURCES tests/fat_run_test.cpp DEPS fat block)
# The crash sweeps (every write of a workload, several fault draws, repair and writes after
# each cut): most of the component's test time, so a test of their own.
# VTR_CRASH_DRAWS=16 multiplies their draws for a soak.
vtr_test(NAME fat_crash_test SOURCES tests/fat_crash_test.cpp DEPS fat block)
vtr_test(NAME fat_claims_test SOURCES tests/fat_claims_test.cpp DEPS fat block)
vtr_test(NAME fat_repair_check_test SOURCES tests/fat_repair_check_test.cpp DEPS fat block)
vtr_fuzz(NAME fat_fuzz SOURCES fuzz/fat_fuzz.cpp DEPS fat block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME fat_repair_fuzz SOURCES fuzz/fat_repair_fuzz.cpp DEPS fat block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/fat_repair_fuzz_corpus)
vtr_example(NAME fat_example SOURCES examples/fat_example.cpp DEPS fat block RUN FOOTPRINT fat)
vtr_benchmark(NAME fat_bench SOURCES benchmarks/fat_bench.cpp DEPS fat block)
