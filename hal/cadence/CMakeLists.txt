cmake_minimum_required(VERSION 3.28)
project(vtr-cadence VERSION 0.2.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Cadence IP blocks (phase 13b): the UART of the Zynq UltraScale+ MPSoC, the console of
# QEMU xlnx-zcu102, and the GEM Ethernet MAC with its MDIO port. Portable register logic
# over regs buses; the GEM over a DMA domain, with the PHY drivers of `phy` on its port.
vtr_library(NAME cadence KIND driver HEADER_ONLY
  DEPS core regs buffer pools async-io machine phy barrier)
vtr_test(NAME cadence_test SOURCES tests/cadence_test.cpp DEPS cadence regs)
vtr_test(NAME cadence_gem_test SOURCES tests/gem_test.cpp DEPS cadence coro)
if(TARGET cadence_gem_test) # the model checks a dma_wmb before each start (decision 0095)
  target_compile_definitions(cadence_gem_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_fuzz(NAME cadence_gem_fuzz SOURCES fuzz/gem_fuzz.cpp DEPS cadence coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME cadence_bench SOURCES benchmarks/cadence_bench.cpp DEPS cadence)
vtr_benchmark(NAME cadence_gem_bench SOURCES benchmarks/gem_bench.cpp DEPS cadence coro)
vtr_example(NAME cadence_first SOURCES examples/cadence_first.cpp examples/who_is_here.hpp
  examples/board_bench.hpp DEPS cadence ethernet executor pools
  OUTPUT examples/cadence_first.out FOOTPRINT cadence)
vtr_example(NAME cadence_faults SOURCES examples/cadence_faults.cpp examples/who_is_here.hpp
  examples/why.hpp examples/board_bench.hpp DEPS cadence ethernet executor pools
  OUTPUT examples/cadence_faults.out)
vtr_example(NAME cadence_serial SOURCES examples/cadence_serial.cpp DEPS cadence regs
  OUTPUT examples/cadence_serial.out)
# Booted by kernel_guides_cadence_qemu (platforms/aarch64-kernel).
vtr_example(NAME cadence_board SOURCES examples/cadence_board.cpp examples/who_is_here.hpp
  examples/why.hpp DEPS cadence ethernet executor pools aarch64 regs BOARD aarch64)
foreach(t cadence_gem_test cadence_gem_fuzz cadence_gem_bench cadence_first cadence_faults)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests
      ${VTR_ROOT}/libraries/net/phy/tests)
  endif()
endforeach()
