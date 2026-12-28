cmake_minimum_required(VERSION 3.28)
project(vtr-serial-port VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Whole lines from any UART (decision 0273): the port, the concept that a UART's driver
# fulfils, and a simulated UART for tests.
vtr_library(NAME serial-port KIND portable HEADER_ONLY DEPS core coro time async-io)
vtr_test(NAME serial_port_test SOURCES tests/serial_port_test.cpp DEPS serial-port)
vtr_test(NAME serial_port_write_test SOURCES tests/serial_port_write_test.cpp
  DEPS serial-port executor random simulation)
vtr_test(NAME serial_port_ask_test SOURCES tests/serial_port_ask_test.cpp
  DEPS serial-port executor simulation)
vtr_fuzz(NAME serial_port_fuzz SOURCES fuzz/serial_port_fuzz.cpp DEPS serial-port
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME serial_port_bench SOURCES benchmarks/serial_port_bench.cpp DEPS serial-port)
vtr_example(NAME serial_port_first SOURCES examples/serial_port_first.cpp
  examples/serial_port_scale.hpp DEPS serial-port executor simulation
  OUTPUT examples/serial_port_first.out FOOTPRINT serial-port)
vtr_example(NAME serial_port_each SOURCES examples/serial_port_each.cpp DEPS serial-port
  OUTPUT examples/serial_port_each.out)
vtr_example(NAME serial_port_label SOURCES examples/serial_port_label.cpp
  DEPS serial-port executor simulation OUTPUT examples/serial_port_label.out)
vtr_example(NAME serial_port_own SOURCES examples/serial_port_own.cpp DEPS serial-port
  OUTPUT examples/serial_port_own.out)
