cmake_minimum_required(VERSION 3.28)
project(vtr-spi-nor VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Serial NOR flash over any spi::device, as a flash::device (decision 0218): the SFDP reader
# and the commands with no I/O, the driver, and a model of the part. Header-only.
vtr_library(NAME spi-nor KIND portable HEADER_ONLY
  DEPS core buffer coro time async-io executor sync random spi flash)
vtr_test(NAME spi_nor_sfdp_test SOURCES tests/spi_nor_sfdp_test.cpp DEPS spi-nor)
vtr_test(NAME spi_nor_test SOURCES tests/spi_nor_test.cpp DEPS spi-nor pools simulation)
vtr_test(NAME spi_nor_open_test SOURCES tests/spi_nor_open_test.cpp DEPS spi-nor pools simulation)
vtr_fuzz(NAME sfdp_fuzz SOURCES fuzz/sfdp_fuzz.cpp DEPS spi-nor
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME spi_nor_example SOURCES examples/spi_nor_example.cpp
  DEPS spi-nor pools simulation RUN FOOTPRINT spi-nor)
vtr_benchmark(NAME spi_nor_bench SOURCES benchmarks/spi_nor_bench.cpp
  DEPS spi-nor pools simulation)
