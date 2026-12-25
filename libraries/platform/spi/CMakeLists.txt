cmake_minimum_required(VERSION 3.28)
project(vtr-spi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# SPI concepts (decision 0088): asynchronous transactions on a controller that serializes
# its devices, a simulated controller with targets and faults, and the contract suite.
vtr_library(NAME spi KIND portable HEADER_ONLY DEPS core buffer coro time async-io)
vtr_test(NAME spi_test SOURCES tests/spi_test.cpp DEPS spi pools)
vtr_test(NAME spi_chip_test SOURCES tests/spi_chip_test.cpp DEPS spi pools executor simulation)
vtr_test(NAME spi_immediate_test SOURCES tests/spi_immediate_test.cpp
  DEPS spi pools executor serial-bus)
vtr_benchmark(NAME spi_bench SOURCES benchmarks/spi_bench.cpp DEPS spi pools)
vtr_example(NAME spi_knob SOURCES examples/spi_knob.cpp DEPS spi executor pools
  OUTPUT examples/spi_knob.out FOOTPRINT spi)
vtr_example(NAME spi_who SOURCES examples/spi_who.cpp examples/spi_who.hpp
  DEPS spi executor pools OUTPUT examples/spi_who.out)
# Booted by kernel_guides_raspi3b_qemu (platforms/aarch64-kernel).
vtr_example(NAME spi_pi SOURCES examples/spi_pi.cpp DEPS spi bcm2835 executor pools
  BOARD aarch64)
