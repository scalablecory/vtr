cmake_minimum_required(VERSION 3.28)
project(vtr-flash VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Raw flash (decision 0218): the device concept, its contract suite and a device in memory
# with power cuts. Header-only; the drivers are libraries of their own (spi-nor).
vtr_library(NAME flash KIND portable HEADER_ONLY DEPS core buffer coro time async-io executor sync random)
vtr_test(NAME flash_test SOURCES tests/flash_test.cpp DEPS flash pools simulation)
vtr_example(NAME flash_first SOURCES examples/flash_first.cpp examples/settings.hpp
  DEPS flash simulation OUTPUT examples/flash_first.out FOOTPRINT flash)
vtr_example(NAME flash_log SOURCES examples/flash_log.cpp DEPS flash simulation
  OUTPUT examples/flash_log.out)
vtr_example(NAME flash_power SOURCES examples/flash_power.cpp examples/settings.hpp
  DEPS flash simulation OUTPUT examples/flash_power.out)
vtr_benchmark(NAME flash_bench SOURCES benchmarks/flash_bench.cpp DEPS flash pools simulation)
