cmake_minimum_required(VERSION 3.28)
project(vtr-bcm2835 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# BCM2835-family peripheral drivers over regs buses (phase 13b): portable register logic,
# tested on any host against register models and booted on QEMU raspi3b by
# platforms/aarch64-kernel.
vtr_library(NAME bcm2835 KIND driver HEADER_ONLY DEPS core regs random time)
vtr_test(NAME bcm2835_test SOURCES tests/bcm2835_test.cpp DEPS bcm2835 regs)
vtr_fuzz(NAME bcm2835_property_fuzz SOURCES fuzz/property_fuzz.cpp DEPS bcm2835
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME bcm2835_bench SOURCES benchmarks/bcm2835_bench.cpp DEPS bcm2835)
vtr_example(NAME bcm2835_example SOURCES examples/firmware_example.cpp DEPS bcm2835 regs RUN
  FOOTPRINT bcm2835)
