cmake_minimum_required(VERSION 3.28)
project(vtr-serial-bus VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# SPI and I2C controller, device and endpoint concepts (decision 0036, "Buses"), the delay
# concept device drivers wait with, and simulated controllers for driver tests.
vtr_library(NAME serial-bus KIND portable HEADER_ONLY)
vtr_test(NAME serial_bus_test SOURCES tests/serial_bus_test.cpp DEPS serial-bus)
vtr_benchmark(NAME serial_bus_bench SOURCES benchmarks/serial_bus_bench.cpp DEPS serial-bus)
vtr_example(NAME serial_bus_example SOURCES examples/serial_bus_example.cpp DEPS serial-bus
            RUN FOOTPRINT serial-bus)
