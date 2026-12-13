cmake_minimum_required(VERSION 3.28)
project(vtr-nvme VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME nvme KIND driver HEADER_ONLY DEPS core buffer async-io pci machine barrier)
# The simulated controller (tests/sim_controller.hpp) serves the tests, the fuzz target,
# the benchmark and the example.
vtr_test(NAME nvme_test SOURCES tests/nvme_test.cpp DEPS nvme pools coro)
if(TARGET nvme_test) # the model checks a dma_wmb before each submission doorbell (0095)
  target_compile_definitions(nvme_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_fuzz(NAME nvme_fuzz SOURCES fuzz/nvme_fuzz.cpp DEPS nvme pools coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME nvme_bench SOURCES benchmarks/nvme_bench.cpp DEPS nvme pools coro)
vtr_example(NAME nvme_example SOURCES examples/nvme_example.cpp DEPS nvme pools coro RUN
  FOOTPRINT nvme)
foreach(t nvme_fuzz nvme_bench nvme_example)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()
