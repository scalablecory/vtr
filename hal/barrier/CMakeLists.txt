cmake_minimum_required(VERSION 3.28)
project(vtr-barrier VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# CPU-device ordering for drivers with DMA rings (decision 0095): dma_wmb, dma_rmb and
# dma_mb, one header with each architecture's instruction. Header-only.
vtr_library(NAME barrier KIND driver HEADER_ONLY)
vtr_test(NAME barrier_test SOURCES tests/barrier_test.cpp DEPS barrier)
if(TARGET barrier_test)
  target_compile_definitions(barrier_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_benchmark(NAME barrier_bench SOURCES benchmarks/barrier_bench.cpp DEPS barrier)
vtr_example(NAME barrier_ring SOURCES examples/barrier_ring.cpp DEPS barrier
  OUTPUT examples/barrier_ring.out FOOTPRINT barrier)
vtr_example(NAME barrier_forgotten SOURCES examples/barrier_forgotten.cpp DEPS barrier
  OUTPUT examples/barrier_forgotten.out)
# The instructions each barrier compiles to on AArch64, RISC-V and x86-64 (clang-20,
# -O2), and the code the ring drivers emit for them: no inner-shareable or C++ fence where
# a device observes (TCG and the models cannot tell the domains apart; decision 0095).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING AND EXISTS /usr/bin/clang++-20)
  add_test(NAME barrier_asm_check COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/asm_check.py /usr/bin/clang++-20 ${VTR_ROOT}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/barrier_asm_probe.cpp)
  set_property(TEST barrier_asm_check APPEND PROPERTY LABELS
    "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/barrier_asm_probe.cpp")
  set_property(TEST barrier_asm_check APPEND PROPERTY LABELS "build-target:barrier_test")
endif()
