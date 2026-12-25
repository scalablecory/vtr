cmake_minimum_required(VERSION 3.28)
project(vtr-adc VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# ADC concepts (decision 0099): channels that convert once or capture a paced buffer of
# samples with gaps reported, the code conversions, a simulated converter with faults, and
# the contract suite.
vtr_library(NAME adc KIND portable HEADER_ONLY DEPS core coro time async-io buffer)
vtr_test(NAME adc_test SOURCES tests/adc_test.cpp DEPS adc pools)
vtr_test(NAME adc_volts_test SOURCES tests/adc_volts_test.cpp DEPS adc executor simulation)
vtr_benchmark(NAME adc_bench SOURCES benchmarks/adc_bench.cpp DEPS adc pools)
vtr_example(NAME adc_battery SOURCES examples/adc_battery.cpp DEPS adc executor
  OUTPUT examples/adc_battery.out FOOTPRINT adc)
vtr_example(NAME adc_average SOURCES examples/adc_average.cpp DEPS adc executor simulation
  OUTPUT examples/adc_average.out)
vtr_example(NAME adc_watch SOURCES examples/adc_watch.cpp DEPS adc executor simulation
  OUTPUT examples/adc_watch.out)
