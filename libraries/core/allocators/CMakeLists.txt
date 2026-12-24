cmake_minimum_required(VERSION 3.28)
project(vtr-allocators VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME allocators KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME allocators_test SOURCES tests/allocators_test.cpp DEPS allocators)
vtr_test(NAME allocator_family_test SOURCES tests/family_test.cpp DEPS allocators TIMEOUT 300)
vtr_test(NAME allocators_chunk_heap_test SOURCES tests/allocators_chunk_heap_test.cpp DEPS allocators)
vtr_test(NAME allocators_giveback_test SOURCES tests/allocators_giveback_test.cpp DEPS allocators)
vtr_test(NAME allocators_burst_test SOURCES tests/allocators_burst_test.cpp DEPS allocators)
vtr_benchmark(NAME allocators_bench SOURCES benchmarks/allocators_bench.cpp DEPS allocators)
vtr_example(NAME allocators_example SOURCES examples/allocators_example.cpp DEPS allocators
  OUTPUT examples/allocators_example.out FOOTPRINT allocators)
vtr_example(NAME allocators_playlist SOURCES examples/allocators_playlist.cpp examples/playlist.hpp
  DEPS allocators OUTPUT examples/allocators_playlist.out)
vtr_example(NAME allocators_jobs SOURCES examples/allocators_jobs.cpp DEPS allocators
  OUTPUT examples/allocators_jobs.out)
vtr_example(NAME allocators_speed SOURCES examples/allocators_speed.cpp DEPS allocators
  OUTPUT examples/allocators_speed.out)
vtr_example(NAME allocators_playlist_test
  SOURCES examples/allocators_playlist_test.cpp examples/playlist.hpp
  DEPS allocators OUTPUT examples/allocators_playlist_test.out)
