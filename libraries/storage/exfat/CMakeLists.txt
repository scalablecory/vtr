cmake_minimum_required(VERSION 3.28)
project(vtr-exfat VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME exfat KIND portable HEADER_ONLY DEPS core buffer coro async-io block)
# The crash sweeps take most of the time; VTR_CRASH_DRAWS=16 multiplies their draws for a
# soak.
vtr_test(NAME exfat_test SOURCES tests/exfat_test.cpp DEPS exfat block TIMEOUT 600)
vtr_test(NAME exfat_check_test SOURCES tests/exfat_check_test.cpp DEPS exfat block)
vtr_test(NAME exfat_cache_test SOURCES tests/exfat_cache_test.cpp DEPS exfat block)
vtr_test(NAME exfat_run_test SOURCES tests/exfat_run_test.cpp DEPS exfat block)
vtr_test(NAME exfat_mend_test SOURCES tests/exfat_mend_test.cpp DEPS exfat block)
vtr_test(NAME exfat_torn_test SOURCES tests/exfat_torn_test.cpp DEPS exfat block)
vtr_test(NAME exfat_lookup_test SOURCES tests/exfat_lookup_test.cpp DEPS exfat block)
vtr_test(NAME exfat_repair_check_test SOURCES tests/exfat_repair_check_test.cpp DEPS exfat block)
vtr_test(NAME exfat_step_test SOURCES tests/exfat_step_test.cpp DEPS exfat block REFUSES_NTH)
vtr_fuzz(NAME exfat_fuzz SOURCES fuzz/exfat_fuzz.cpp DEPS exfat block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME exfat_repair_fuzz SOURCES fuzz/exfat_repair_fuzz.cpp DEPS exfat block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/exfat_repair_fuzz_corpus)
vtr_example(NAME exfat_example SOURCES examples/exfat_example.cpp DEPS exfat block RUN FOOTPRINT exfat)
vtr_benchmark(NAME exfat_bench SOURCES benchmarks/exfat_bench.cpp DEPS exfat block)
