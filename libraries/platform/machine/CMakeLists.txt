cmake_minimum_required(VERSION 3.28)
project(vtr-machine VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME machine KIND portable HEADER_ONLY DEPS core buffer)
vtr_test(NAME machine_test SOURCES tests/machine_test.cpp DEPS machine)
vtr_test(NAME machine_serial_line_test SOURCES tests/machine_serial_line_test.cpp DEPS machine)
vtr_test(NAME machine_host_dma_test SOURCES tests/machine_host_dma_test.cpp DEPS machine)
vtr_benchmark(NAME machine_bench SOURCES benchmarks/machine_bench.cpp DEPS machine)
vtr_example(NAME machine_console SOURCES examples/machine_console.cpp DEPS machine
  OUTPUT examples/machine_console.out FOOTPRINT machine)
vtr_example(NAME machine_dma SOURCES examples/machine_dma.cpp DEPS machine
  OUTPUT examples/machine_dma.out)
