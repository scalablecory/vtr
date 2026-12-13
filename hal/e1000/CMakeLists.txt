cmake_minimum_required(VERSION 3.28)
project(vtr-e1000 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Intel gigabit controllers (phase 13b): the 82574L (QEMU e1000e) and the 82576 (QEMU igb),
# one driver over a register bus and a DMA domain with a chip each. Header-only.
vtr_library(NAME e1000 KIND driver HEADER_ONLY DEPS core buffer pools async-io pci machine regs barrier)
vtr_test(NAME e1000_test SOURCES tests/e1000_test.cpp DEPS e1000 coro)
if(TARGET e1000_test) # the model checks a dma_wmb before each tail move (decision 0095)
  target_compile_definitions(e1000_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_fuzz(NAME e1000_writeback_fuzz SOURCES fuzz/writeback_fuzz.cpp DEPS e1000 coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME e1000_bench SOURCES benchmarks/e1000_bench.cpp DEPS e1000 coro)
vtr_example(NAME e1000_example SOURCES examples/e1000_example.cpp DEPS e1000 coro RUN
  FOOTPRINT e1000)
foreach(t e1000_writeback_fuzz e1000_bench e1000_example)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()
