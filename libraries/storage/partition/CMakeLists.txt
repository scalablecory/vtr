cmake_minimum_required(VERSION 3.28)
project(vtr-partition VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME partition KIND portable HEADER_ONLY
  DEPS core allocators buffer coro async-io block random)
vtr_test(NAME partition_disk_test SOURCES tests/partition_disk_test.cpp
  tests/partition_repair_test.cpp DEPS partition block)
vtr_example(NAME partition_target SOURCES examples/partition_target.cpp
  DEPS partition block executor random OUTPUT examples/partition_target.out)
vtr_test(NAME partition_test SOURCES tests/partition_test.cpp tests/partition_identify_test.cpp
  DEPS partition block)
vtr_test(NAME partition_format_test SOURCES tests/partition_format_test.cpp
  tests/partition_data_test.cpp tests/partition_volume_test.cpp DEPS partition)
vtr_fuzz(NAME partition_fuzz SOURCES fuzz/partition_fuzz.cpp DEPS partition block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME partition_first SOURCES examples/partition_first.cpp examples/partition_list.hpp
  DEPS partition block OUTPUT examples/partition_first.out FOOTPRINT partition)
vtr_example(NAME partition_file SOURCES examples/partition_file.cpp examples/partition_list.hpp
  DEPS partition uring executor OUTPUT examples/partition_file.out
  DRIVER examples/partition_file.py)
vtr_example(NAME partition_open SOURCES examples/partition_open.cpp DEPS partition block
  OUTPUT examples/partition_open.out)
vtr_example(NAME partition_trouble SOURCES examples/partition_trouble.cpp
  examples/partition_list.hpp DEPS partition block OUTPUT examples/partition_trouble.out)
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(partition_cost_output "")
if(CMAKE_CXX_FLAGS OR CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # other frames: a sanitizer's, or another target's
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(partition_cost_output OUTPUT examples/partition_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(partition_cost_output OUTPUT examples/partition_cost.clang.out)
endif()
vtr_example(NAME partition_cost SOURCES examples/partition_cost.cpp DEPS partition block
  ${partition_cost_output})
vtr_benchmark(NAME partition_bench SOURCES benchmarks/partition_bench.cpp DEPS partition block)
