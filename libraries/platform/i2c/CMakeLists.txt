cmake_minimum_required(VERSION 3.28)
project(vtr-i2c VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# I2C concepts (decision 0088): asynchronous transactions with repeated STARTs on a
# controller that serializes its devices, the bus failures named (NACK, arbitration, clock
# stretching, a stuck bus), a simulated controller with targets and faults, and the
# contract suite.
vtr_library(NAME i2c KIND portable HEADER_ONLY DEPS core buffer coro time async-io)
vtr_test(NAME i2c_test SOURCES tests/i2c_test.cpp DEPS i2c pools)
vtr_test(NAME i2c_chip_test SOURCES tests/i2c_chip_test.cpp DEPS i2c pools executor simulation)
vtr_test(NAME i2c_immediate_test SOURCES tests/i2c_immediate_test.cpp
  DEPS i2c pools executor serial-bus)
vtr_benchmark(NAME i2c_bench SOURCES benchmarks/i2c_bench.cpp DEPS i2c pools)
vtr_example(NAME i2c_rooms SOURCES examples/i2c_rooms.cpp DEPS i2c executor pools
  OUTPUT examples/i2c_rooms.out FOOTPRINT i2c)
vtr_example(NAME i2c_starts SOURCES examples/i2c_starts.cpp examples/i2c_starts.hpp
  DEPS i2c executor pools simulation OUTPUT examples/i2c_starts.out)
# Booted by kernel_guides_raspi3b_qemu (platforms/aarch64-kernel).
vtr_example(NAME i2c_pi SOURCES examples/i2c_pi.cpp DEPS i2c bcm2835 executor pools
  BOARD aarch64)
