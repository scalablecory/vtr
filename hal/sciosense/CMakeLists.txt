cmake_minimum_required(VERSION 3.28)
project(vtr-sciosense VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# ScioSense parts on SPI (decisions 0025, 0036): the AS6500 time-to-digital converter.
# Header-only, over a serial-bus endpoint; its results are decoded by gpsdo's capture
# path. Register model in include/vtr/sciosense/testing/.
vtr_library(NAME sciosense KIND driver HEADER_ONLY DEPS serial-bus gpsdo)
vtr_test(NAME sciosense_test SOURCES tests/sciosense_test.cpp DEPS sciosense serial-bus gpsdo)
vtr_fuzz(NAME sciosense_as6500_fuzz SOURCES fuzz/as6500_fuzz.cpp DEPS sciosense serial-bus gpsdo
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_benchmark(NAME sciosense_bench SOURCES benchmarks/sciosense_bench.cpp DEPS sciosense serial-bus gpsdo)
vtr_example(NAME sciosense_range SOURCES examples/sciosense_range.cpp examples/sciosense_range.hpp
  DEPS sciosense serial-bus gpsdo OUTPUT examples/sciosense_range.out FOOTPRINT sciosense)
vtr_example(NAME sciosense_board SOURCES examples/sciosense_board.cpp
  DEPS sciosense gpsdo rp2350 regs BOARD arm)
vtr_example(NAME sciosense_pps SOURCES examples/sciosense_pps.cpp
  DEPS sciosense serial-bus gpsdo OUTPUT examples/sciosense_pps.out)
vtr_example(NAME sciosense_faults SOURCES examples/sciosense_faults.cpp
  DEPS sciosense serial-bus gpsdo OUTPUT examples/sciosense_faults.out)
