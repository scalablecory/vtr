cmake_minimum_required(VERSION 3.28)
project(vtr-spi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# SPI concepts (decision 0088): asynchronous transactions on a controller that serializes
# its devices, a simulated controller with targets and faults, and the contract suite.
vtr_library(NAME spi KIND portable HEADER_ONLY DEPS core buffer coro time async-io)
vtr_test(NAME spi_test SOURCES tests/spi_test.cpp DEPS spi pools)
vtr_benchmark(NAME spi_bench SOURCES benchmarks/spi_bench.cpp DEPS spi pools)
vtr_example(NAME spi_example SOURCES examples/spi_example.cpp DEPS spi RUN FOOTPRINT spi)
