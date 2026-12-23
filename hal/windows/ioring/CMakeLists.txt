cmake_minimum_required(VERSION 3.28)
project(vtr-ioring VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ioring KIND hosted DEPS iocp async-io allocators
  SOURCES src/ring.cpp src/block.cpp)
target_link_libraries(vtr_ioring PUBLIC ntdll)
foreach(name IN ITEMS block registered ring)
  vtr_test(NAME ioring_${name}_test SOURCES tests/ioring_${name}_test.cpp tests/scratch_file.cpp
    DEPS ioring pools)
endforeach()
vtr_example(NAME ioring_copy SOURCES examples/ioring_copy.cpp tests/scratch_file.cpp
  DEPS ioring pools RUN)
vtr_benchmark(NAME ioring_bench SOURCES benchmarks/ioring_bench.cpp tests/scratch_file.cpp
  DEPS ioring pools)
