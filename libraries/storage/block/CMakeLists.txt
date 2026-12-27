cmake_minimum_required(VERSION 3.28)
project(vtr-block VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME block KIND portable HEADER_ONLY DEPS core allocators buffer coro async-io)
vtr_test(NAME block_test SOURCES tests/block_test.cpp DEPS block pools)
vtr_test(NAME block_simple_test SOURCES tests/block_simple_test.cpp DEPS block pools)
vtr_test(NAME block_cuts_test SOURCES tests/block_cuts_test.cpp DEPS block)
vtr_test(NAME block_refused_test SOURCES tests/block_refused_test.cpp DEPS block)
if(TARGET block_refused_test)
  # It brings a page source of its own, in place of the build's (refused_frames.hpp).
  set_target_properties(block_refused_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(block_refused_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
vtr_example(NAME block_target SOURCES examples/block_target.cpp DEPS block
  OUTPUT examples/block_target.out)
vtr_test(NAME block_power_test SOURCES tests/block_power_test.cpp DEPS block)
vtr_test(NAME block_cache_test SOURCES tests/block_cache_test.cpp DEPS block)
vtr_test(NAME block_run_test SOURCES tests/block_run_test.cpp DEPS block)
vtr_test(NAME block_image_test SOURCES tests/block_image_test.cpp examples/write_image.hpp
  DEPS block)
vtr_example(NAME block_first SOURCES examples/block_first.cpp examples/write_image.hpp
  DEPS block executor OUTPUT examples/block_first.out FOOTPRINT block)
vtr_example(NAME block_file SOURCES examples/block_file.cpp examples/write_image.hpp
  DEPS block uring executor OUTPUT examples/block_file.out DRIVER examples/block_file.py)
vtr_example(NAME block_trouble SOURCES examples/block_trouble.cpp examples/write_image.hpp
  DEPS block OUTPUT examples/block_trouble.out)
vtr_benchmark(NAME block_bench SOURCES benchmarks/block_bench.cpp DEPS block)
