cmake_minimum_required(VERSION 3.28)
project(vtr-allocators VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME allocators KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME allocators_test SOURCES tests/allocators_test.cpp DEPS allocators)
vtr_test(NAME allocator_family_test SOURCES tests/allocators_family_test.cpp
  DEPS allocators TIMEOUT 300)
vtr_test(NAME allocators_chunk_heap_test SOURCES tests/allocators_chunk_heap_test.cpp DEPS allocators)
vtr_test(NAME allocators_cold_runs_test SOURCES tests/allocators_cold_runs_test.cpp DEPS allocators)
vtr_test(NAME allocators_giveback_test SOURCES tests/allocators_giveback_test.cpp DEPS allocators)
vtr_test(NAME allocators_burst_test SOURCES tests/allocators_burst_test.cpp DEPS allocators)
vtr_test(NAME allocators_poison_test SOURCES tests/allocators_poison_test.cpp DEPS allocators)
if(TARGET allocators_poison_test)
  # The pages of every other build, where a chunk that goes back is not freed by a sanitizer.
  target_compile_definitions(allocators_poison_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
# A program that brings its own `new`. Under AddressSanitizer and ThreadSanitizer the header
# leaves theirs, which ends the program in its own way.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=(address|thread)")
  vtr_test(NAME allocators_new_or_crash_test SOURCES tests/allocators_new_or_crash_test.cpp
    DEPS allocators)
endif()
vtr_benchmark(NAME allocators_bench SOURCES benchmarks/allocators_bench.cpp DEPS allocators)
vtr_example(NAME allocators_example SOURCES examples/allocators_example.cpp DEPS allocators
  OUTPUT examples/allocators_example.out FOOTPRINT allocators)
vtr_example(NAME allocators_upload SOURCES examples/allocators_upload.cpp DEPS allocators
  OUTPUT examples/allocators_upload.out)
vtr_example(NAME allocators_playlist SOURCES examples/allocators_playlist.cpp examples/playlist.hpp
  DEPS allocators OUTPUT examples/allocators_playlist.out)
# Microsoft's std::list takes a block of its own, empty or not, so its counts are one more.
set(allocators_jobs_output OUTPUT examples/allocators_jobs.out)
if(WIN32)
  set(allocators_jobs_output "")
endif()
vtr_example(NAME allocators_jobs SOURCES examples/allocators_jobs.cpp DEPS allocators
  ${allocators_jobs_output})
vtr_example(NAME allocators_speed SOURCES examples/allocators_speed.cpp DEPS allocators
  OUTPUT examples/allocators_speed.out)
vtr_example(NAME allocators_playlist_test
  SOURCES examples/allocators_playlist_test.cpp examples/playlist.hpp
  DEPS allocators OUTPUT examples/allocators_playlist_test.out)
