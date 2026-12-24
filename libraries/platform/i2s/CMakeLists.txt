cmake_minimum_required(VERSION 3.28)
project(vtr-i2s VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# I2S concepts (decision 0088): a stream port that plays and captures buffers of frames
# back to back and reports gaps, a simulated controller with a far end and faults, and the
# contract suite.
vtr_library(NAME i2s KIND portable HEADER_ONLY DEPS core buffer coro time async-io)
vtr_test(NAME i2s_test SOURCES tests/i2s_test.cpp DEPS i2s pools)
vtr_benchmark(NAME i2s_bench SOURCES benchmarks/i2s_bench.cpp DEPS i2s pools)
vtr_example(NAME i2s_first SOURCES examples/i2s_first.cpp examples/i2s_tone.hpp
  DEPS i2s executor simulation OUTPUT examples/i2s_first.out FOOTPRINT i2s)
vtr_example(NAME i2s_meter SOURCES examples/i2s_meter.cpp DEPS i2s executor simulation
  OUTPUT examples/i2s_meter.out)
vtr_example(NAME i2s_pi SOURCES examples/i2s_pi.cpp DEPS i2s executor bcm2835
  BOARD aarch64)
