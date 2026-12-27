cmake_minimum_required(VERSION 3.28)
project(vtr-virtio VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME virtio KIND driver HEADER_ONLY DEPS core buffer pools async-io pci machine barrier
  allocators coro time)
# The device model with segmentation (tests/sim_device.hpp) cuts frames with netstack's
# segmentation.hpp, the reference a NIC is held to; the driver does not depend on it.
vtr_test(NAME virtio_test SOURCES tests/virtio_test.cpp tests/virtio_pci_test.cpp
  tests/virtio_reinit_test.cpp DEPS virtio netstack)
vtr_fuzz(NAME virtio_used_ring_fuzz SOURCES fuzz/used_ring_fuzz.cpp DEPS virtio coro netstack
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
if(TARGET virtio_used_ring_fuzz)
  target_include_directories(virtio_used_ring_fuzz PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
vtr_fuzz(NAME virtio_pci_fuzz SOURCES fuzz/pci_fuzz.cpp DEPS virtio
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/pci_corpus)
if(TARGET virtio_pci_fuzz)
  target_include_directories(virtio_pci_fuzz PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
vtr_benchmark(NAME virtio_bench SOURCES benchmarks/virtio_bench.cpp DEPS virtio netstack)
if(TARGET virtio_bench)
  target_include_directories(virtio_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
# The usage guide's programs: three on a simulated machine, two for a virtual machine without
# an operating system, which platforms/x86_64-uefi boots through virtio_image.cpp
# (guides_virtio_qemu).
vtr_example(NAME virtio_frames SOURCES examples/virtio_frames.cpp
  DEPS virtio executor pools simulation OUTPUT examples/virtio_frames.out)
vtr_example(NAME virtio_first SOURCES examples/virtio_first.cpp examples/count_on_ours.hpp
  examples/start_counter.hpp DEPS virtio executor simulation OUTPUT examples/virtio_first.out
  FOOTPRINT virtio)
vtr_example(NAME virtio_faults SOURCES examples/virtio_faults.cpp examples/start_counter.hpp
  DEPS virtio executor simulation OUTPUT examples/virtio_faults.out)
vtr_example(NAME virtio_disk SOURCES examples/virtio_disk.cpp examples/count_on_ours.hpp
  examples/start_counter.hpp examples/machine.hpp DEPS virtio executor x86_64 BOARD x86_64)
vtr_example(NAME virtio_network SOURCES examples/virtio_network.cpp examples/machine.hpp
  DEPS virtio dhcp executor netstack x86_64 BOARD x86_64)
vtr_example(NAME virtio_image SOURCES examples/virtio_image.cpp examples/machine.hpp
  DEPS virtio async-io random x86_64 BOARD x86_64)

# virtio-blk (blk.hpp): tests, fuzz target and benchmark.
vtr_test(NAME virtio_blk_test SOURCES tests/blk_test.cpp DEPS virtio pools)
vtr_test(NAME virtio_timed_disk_test SOURCES tests/virtio_timed_disk_test.cpp
  DEPS virtio coro executor pools)
vtr_fuzz(NAME virtio_blk_fuzz SOURCES fuzz/blk_fuzz.cpp DEPS virtio pools coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/blk_corpus)
vtr_benchmark(NAME virtio_blk_bench SOURCES benchmarks/blk_bench.cpp DEPS virtio executor pools)
# The disk and the card in one call (disk.hpp, card.hpp), on a simulated machine.
vtr_test(NAME virtio_disk_test SOURCES tests/virtio_disk_test.cpp
  DEPS virtio allocators coro executor simulation)
vtr_test(NAME virtio_card_test SOURCES tests/virtio_card_test.cpp
  DEPS virtio allocators coro executor pools simulation)
# Its page heap is closed by the test, so it has a page source of its own.
vtr_test(NAME virtio_memory_test SOURCES tests/virtio_memory_test.cpp
  DEPS virtio allocators coro executor pools simulation)
if(TARGET virtio_memory_test)
  set_target_properties(virtio_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(virtio_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
# The device models check a store-ordering barrier before each notification (0095).
foreach(t virtio_test virtio_blk_test virtio_timed_disk_test virtio_disk_test virtio_card_test)
  if(TARGET ${t})
    target_compile_definitions(${t} PRIVATE VTR_BARRIER_TRACE)
  endif()
endforeach()
