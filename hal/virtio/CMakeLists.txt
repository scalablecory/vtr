cmake_minimum_required(VERSION 3.28)
project(vtr-virtio VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME virtio KIND driver HEADER_ONLY DEPS core buffer pools async-io pci machine)
# The device model (tests/sim_device.hpp) cuts segmented frames with netstack's
# segmentation.hpp, the reference a NIC is held to; the driver does not depend on it.
vtr_test(NAME virtio_test SOURCES tests/virtio_test.cpp DEPS virtio netstack)
vtr_fuzz(NAME virtio_used_ring_fuzz SOURCES fuzz/used_ring_fuzz.cpp DEPS virtio coro netstack
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
if(TARGET virtio_used_ring_fuzz)
  target_include_directories(virtio_used_ring_fuzz PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
vtr_benchmark(NAME virtio_bench SOURCES benchmarks/virtio_bench.cpp DEPS virtio netstack)
if(TARGET virtio_bench)
  target_include_directories(virtio_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
vtr_example(NAME virtio_example SOURCES examples/virtio_example.cpp DEPS virtio netstack RUN FOOTPRINT virtio)
if(TARGET virtio_example)
  target_include_directories(virtio_example PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
