cmake_minimum_required(VERSION 3.28)
project(vtr-ti VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Texas Instruments parts on SPI and I2C (decisions 0025, 0036): the DAC8830 16-bit DAC and
# the TMP117 temperature sensor. Header-only drivers over serial-bus endpoints; register
# models in include/vtr/ti/testing/.
vtr_library(NAME ti KIND driver HEADER_ONLY DEPS serial-bus i2c coro time async-io)
vtr_test(NAME ti_test SOURCES tests/ti_test.cpp DEPS ti serial-bus)
vtr_test(NAME ti_tasks_test SOURCES tests/ti_tasks_test.cpp
  DEPS ti serial-bus i2c spi coro executor pools core)
vtr_test(NAME ti_thermometer_test SOURCES tests/ti_thermometer_test.cpp
  DEPS ti serial-bus i2c coro executor pools time)
vtr_test(NAME ti_lamp_test SOURCES tests/ti_lamp_test.cpp
  DEPS ti serial-bus i2c gpio coro executor pools async-io simulation)
vtr_test(NAME ti_lamp_pico2_test SOURCES tests/ti_lamp_pico2_test.cpp
  DEPS ti pico2 gpio coro executor async-io core)
vtr_fuzz(NAME ti_tmp117_fuzz SOURCES fuzz/tmp117_fuzz.cpp DEPS ti serial-bus
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_benchmark(NAME ti_bench SOURCES benchmarks/ti_bench.cpp DEPS ti serial-bus)
vtr_example(NAME ti_thermometer SOURCES examples/ti_thermometer.cpp DEPS ti serial-bus
  OUTPUT examples/ti_thermometer.out FOOTPRINT ti)
vtr_example(NAME ti_lamp SOURCES examples/ti_lamp.cpp examples/ti_lamp.hpp
  DEPS ti serial-bus i2c gpio coro executor pools async-io simulation
  OUTPUT examples/ti_lamp.out)
vtr_example(NAME ti_lamp_pico2 SOURCES examples/ti_lamp_pico2.cpp examples/ti_lamp_pico2.hpp
  examples/ti_lamp.hpp DEPS ti pico2 gpio coro executor async-io BOARD arm)
vtr_example(NAME ti_loop SOURCES examples/ti_loop.cpp DEPS ti serial-bus
  OUTPUT examples/ti_loop.out)
vtr_example(NAME ti_voltage SOURCES examples/ti_voltage.cpp DEPS ti serial-bus
  OUTPUT examples/ti_voltage.out)
vtr_example(NAME ti_faults SOURCES examples/ti_faults.cpp DEPS ti serial-bus
  OUTPUT examples/ti_faults.out)
