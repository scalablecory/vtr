cmake_minimum_required(VERSION 3.28)
project(vtr-ioring VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ioring KIND hosted DEPS iocp async-io allocators
  SOURCES src/ring.cpp src/block.cpp)
target_link_libraries(vtr_ioring PUBLIC ntdll)
foreach(name IN ITEMS block open registered ring)
  vtr_test(NAME ioring_${name}_test DEPS ioring pools
    SOURCES tests/ioring_${name}_test.cpp tests/ioring_scratch_file.cpp)
endforeach()
vtr_example(NAME ioring_copy SOURCES examples/ioring_copy.cpp tests/ioring_scratch_file.cpp
  DEPS ioring pools OUTPUT examples/ioring_copy.out)
foreach(name IN ITEMS first save batch cost)
  vtr_example(NAME ioring_${name} SOURCES examples/ioring_${name}.cpp
    DEPS ioring executor pools OUTPUT examples/ioring_${name}.out)
endforeach()
vtr_benchmark(NAME ioring_bench SOURCES benchmarks/ioring_bench.cpp tests/ioring_scratch_file.cpp
  DEPS ioring pools)
