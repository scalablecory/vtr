cmake_minimum_required(VERSION 3.28)
project(vtr-serial-bus VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# SPI and I2C controller, device and endpoint concepts (decision 0036, "Buses"), the delay
# concept device drivers wait with, what a driver is written with (registers, bounded waits:
# decision 0274), a controller made of pins, and simulated controllers for driver tests.
vtr_library(NAME serial-bus KIND portable HEADER_ONLY DEPS time)
vtr_test(NAME serial_bus_test SOURCES tests/serial_bus_test.cpp DEPS serial-bus)
vtr_test(NAME serial_bus_driver_test SOURCES tests/serial_bus_driver_test.cpp DEPS serial-bus)
vtr_benchmark(NAME serial_bus_bench SOURCES benchmarks/serial_bus_bench.cpp DEPS serial-bus)
vtr_example(NAME serial_bus_clock SOURCES examples/serial_bus_clock.cpp DEPS serial-bus
  OUTPUT examples/serial_bus_clock.out)
vtr_example(NAME serial_bus_scan SOURCES examples/serial_bus_scan.cpp DEPS serial-bus
  OUTPUT examples/serial_bus_scan.out FOOTPRINT serial-bus)
vtr_example(NAME serial_bus_oven SOURCES examples/serial_bus_oven.cpp DEPS serial-bus
  OUTPUT examples/serial_bus_oven.out)
vtr_example(NAME serial_bus_eeprom SOURCES examples/serial_bus_eeprom.cpp DEPS serial-bus
  OUTPUT examples/serial_bus_eeprom.out)
vtr_example(NAME serial_bus_pins SOURCES examples/serial_bus_pins.cpp DEPS serial-bus
  OUTPUT examples/serial_bus_pins.out)
