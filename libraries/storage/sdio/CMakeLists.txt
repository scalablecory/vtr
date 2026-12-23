cmake_minimum_required(VERSION 3.28)
project(vtr-sdio VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# SDIO cards over a controller that can take them (decision 0219): the commands, registers
# and the CIS reader without I/O, the bus, and a simulated card. Header-only.
vtr_library(NAME sdio KIND portable HEADER_ONLY
  DEPS core buffer coro time async-io executor sync sd)
vtr_test(NAME sdio_protocol_test SOURCES tests/sdio_protocol_test.cpp DEPS sdio)
vtr_test(NAME sdio_bus_test SOURCES tests/sdio_bus_test.cpp DEPS sdio pools simulation)
vtr_test(NAME sdio_enable_test SOURCES tests/sdio_enable_test.cpp DEPS sdio pools simulation)
vtr_test(NAME sdio_fault_test SOURCES tests/sdio_fault_test.cpp DEPS sdio pools simulation)
vtr_test(NAME sdio_logged_card_test SOURCES tests/sdio_logged_card_test.cpp
  DEPS sdio pools simulation)
vtr_fuzz(NAME sdio_card_fuzz SOURCES fuzz/sdio_card_fuzz.cpp DEPS sdio pools simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME sdio_example SOURCES examples/sdio_example.cpp DEPS sdio pools simulation
  RUN FOOTPRINT sdio)
vtr_benchmark(NAME sdio_bench SOURCES benchmarks/sdio_bench.cpp DEPS sdio pools simulation)
