cmake_minimum_required(VERSION 3.28)
project(vtr-ti VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Texas Instruments parts on SPI and I2C (decisions 0025, 0036): the DAC8830 16-bit DAC and
# the TMP117 temperature sensor. Header-only drivers over serial-bus endpoints; register
# models in tests/dac8830_model.hpp and tests/tmp117_model.hpp.
vtr_library(NAME ti KIND driver HEADER_ONLY DEPS serial-bus)
vtr_test(NAME ti_test SOURCES tests/ti_test.cpp DEPS ti serial-bus)
vtr_fuzz(NAME ti_tmp117_fuzz SOURCES fuzz/tmp117_fuzz.cpp DEPS ti serial-bus
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_benchmark(NAME ti_bench SOURCES benchmarks/ti_bench.cpp DEPS ti serial-bus)
vtr_example(NAME ti_thermometer SOURCES examples/ti_thermometer.cpp DEPS ti serial-bus
  OUTPUT examples/ti_thermometer.out FOOTPRINT ti)
vtr_example(NAME ti_board SOURCES examples/ti_board.cpp DEPS ti rp2350 regs BOARD arm)
vtr_example(NAME ti_loop SOURCES examples/ti_loop.cpp DEPS ti serial-bus
  OUTPUT examples/ti_loop.out)
vtr_example(NAME ti_voltage SOURCES examples/ti_voltage.cpp DEPS ti serial-bus
  OUTPUT examples/ti_voltage.out)
vtr_example(NAME ti_faults SOURCES examples/ti_faults.cpp DEPS ti serial-bus
  OUTPUT examples/ti_faults.out)
