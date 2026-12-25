cmake_minimum_required(VERSION 3.28)
project(vtr-pools VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME pools KIND portable HEADER_ONLY DEPS core buffer allocators)
# A Debug build overwrites the memory that goes back to a pool or an arena (buffer_pool.hpp).
# On the interface: the pools are headers, so whoever includes them needs the same answer.
target_compile_definitions(vtr_pools INTERFACE $<$<CONFIG:Debug>:VTR_DEBUG_FILL>)
vtr_test(NAME pools_test SOURCES tests/pools_test.cpp DEPS pools)
vtr_test(NAME pools_paged_test SOURCES tests/pools_paged_test.cpp DEPS pools)
vtr_test(NAME pools_object_test SOURCES tests/pools_object_test.cpp DEPS pools)
vtr_benchmark(NAME pools_bench SOURCES benchmarks/pools_bench.cpp DEPS pools)
vtr_example(NAME pools_example SOURCES examples/pools_example.cpp DEPS pools
  OUTPUT examples/pools_example.out)
vtr_example(NAME pools_village SOURCES examples/pools_village.cpp examples/post.hpp
  DEPS pools OUTPUT examples/pools_village.out)
vtr_example(NAME pools_fireworks SOURCES examples/pools_fireworks.cpp DEPS pools
  OUTPUT examples/pools_fireworks.out FOOTPRINT pools)
vtr_example(NAME pools_used SOURCES examples/pools_used.cpp examples/post.hpp
  DEPS pools OUTPUT examples/pools_used.out)
vtr_example(NAME pools_post_test SOURCES examples/pools_post_test.cpp examples/post.hpp
  DEPS pools OUTPUT examples/pools_post_test.out)
