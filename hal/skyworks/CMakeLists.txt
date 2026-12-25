cmake_minimum_required(VERSION 3.28)
project(vtr-skyworks VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Skyworks (formerly Silicon Labs) timing parts on I2C (decisions 0025, 0036): the Si534x
# clock generators, used on the HAT as the Si5340 ensemble synthesizer. Header-only, over a
# serial-bus endpoint. Register model in include/vtr/skyworks/testing/.
vtr_library(NAME skyworks KIND driver HEADER_ONLY DEPS serial-bus)
vtr_test(NAME skyworks_test SOURCES tests/skyworks_test.cpp DEPS skyworks serial-bus)
vtr_fuzz(NAME skyworks_si534x_fuzz SOURCES fuzz/si534x_fuzz.cpp DEPS skyworks serial-bus
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_benchmark(NAME skyworks_bench SOURCES benchmarks/skyworks_bench.cpp DEPS skyworks serial-bus)
vtr_example(NAME skyworks_first SOURCES examples/skyworks_first.cpp DEPS skyworks serial-bus
  OUTPUT examples/skyworks_first.out FOOTPRINT skyworks)
vtr_example(NAME skyworks_board SOURCES examples/skyworks_board.cpp DEPS skyworks rp2350 regs
  BOARD arm)
vtr_example(NAME skyworks_slide SOURCES examples/skyworks_slide.cpp DEPS skyworks serial-bus
  OUTPUT examples/skyworks_slide.out)
vtr_example(NAME skyworks_power SOURCES examples/skyworks_power.cpp DEPS skyworks serial-bus
  OUTPUT examples/skyworks_power.out)
vtr_example(NAME skyworks_loop SOURCES examples/skyworks_loop.cpp DEPS skyworks serial-bus
  OUTPUT examples/skyworks_loop.out)
vtr_example(NAME skyworks_faults SOURCES examples/skyworks_faults.cpp DEPS skyworks serial-bus
  OUTPUT examples/skyworks_faults.out)
