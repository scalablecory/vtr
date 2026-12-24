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
vtr_example(NAME skyworks_example SOURCES examples/skyworks_example.cpp DEPS skyworks serial-bus
            RUN FOOTPRINT skyworks)
