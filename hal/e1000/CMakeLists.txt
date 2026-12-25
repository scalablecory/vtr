cmake_minimum_required(VERSION 3.28)
project(vtr-e1000 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Intel gigabit controllers (phase 13b): the 82574L (QEMU e1000e) and the 82576 (QEMU igb),
# one driver over a register bus and a DMA domain with a chip each. Header-only.
vtr_library(NAME e1000 KIND driver HEADER_ONLY DEPS core allocators buffer pools async-io pci machine
  regs time barrier)
vtr_test(NAME e1000_test SOURCES tests/e1000_test.cpp DEPS e1000 coro)
vtr_test(NAME e1000_card_test SOURCES tests/e1000_card_test.cpp DEPS e1000 executor simulation)
foreach(t e1000_test e1000_card_test)
  if(TARGET ${t}) # the model checks a dma_wmb before each tail move (decision 0095)
    target_compile_definitions(${t} PRIVATE VTR_BARRIER_TRACE)
  endif()
endforeach()
vtr_fuzz(NAME e1000_writeback_fuzz SOURCES fuzz/writeback_fuzz.cpp DEPS e1000 coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME e1000_bench SOURCES benchmarks/e1000_bench.cpp DEPS e1000 coro)
vtr_example(NAME e1000_first SOURCES examples/e1000_first.cpp examples/card_bench.hpp
  examples/socket_check.hpp DEPS e1000 executor ethernet simulation OUTPUT examples/e1000_first.out
  FOOTPRINT e1000)
vtr_example(NAME e1000_faults SOURCES examples/e1000_faults.cpp examples/card_bench.hpp
  DEPS e1000 executor ethernet simulation OUTPUT examples/e1000_faults.out)
# Booted by guides_e1000_qemu (platforms/x86_64-uefi).
vtr_example(NAME e1000_pc SOURCES examples/e1000_pc.cpp examples/socket_check.hpp
  DEPS e1000 executor ethernet pools pci x86_64 BOARD x86_64)
