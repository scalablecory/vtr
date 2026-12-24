cmake_minimum_required(VERSION 3.28)
project(vtr-core-cache VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Separate from `allocators` so single-core users do not depend on `sync` (decision 0029:
# the single-core profile carries nothing of the multicore heap).
vtr_library(NAME core-cache KIND portable HEADER_ONLY DEPS core sync)
vtr_test(NAME core_cache_test SOURCES tests/core_cache_test.cpp DEPS core-cache TIMEOUT 300)
vtr_example(NAME core_cache_example SOURCES examples/core_cache_example.cpp DEPS core-cache
  OUTPUT examples/core_cache_example.out FOOTPRINT core-cache)
vtr_example(NAME core_cache_left SOURCES examples/core_cache_left.cpp DEPS core-cache
  OUTPUT examples/core_cache_left.out)
vtr_benchmark(NAME core_cache_bench SOURCES benchmarks/core_cache_bench.cpp DEPS core-cache)
