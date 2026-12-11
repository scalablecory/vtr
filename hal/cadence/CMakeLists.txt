cmake_minimum_required(VERSION 3.28)
project(vtr-cadence VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Cadence IP blocks (phase 13b): the UART of the Zynq UltraScale+ MPSoC, the console of
# QEMU xlnx-zcu102; the GEM Ethernet MAC joins it. Portable register logic over regs buses.
vtr_library(NAME cadence KIND driver HEADER_ONLY DEPS regs)
vtr_test(NAME cadence_test SOURCES tests/cadence_test.cpp DEPS cadence regs)
vtr_benchmark(NAME cadence_bench SOURCES benchmarks/cadence_bench.cpp DEPS cadence)
vtr_example(NAME cadence_example SOURCES examples/uart_example.cpp DEPS cadence regs RUN
  FOOTPRINT cadence)
