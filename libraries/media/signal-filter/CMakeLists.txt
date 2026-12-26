cmake_minimum_required(VERSION 3.28)
project(vtr-signal-filter VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME signal-filter KIND portable HEADER_ONLY DEPS core fmath)
vtr_test(NAME signal_filter_test SOURCES tests/section_test.cpp DEPS signal-filter)
vtr_test(NAME signal_filter_chain_test SOURCES tests/signal_filter_chain_test.cpp
  DEPS signal-filter)
vtr_benchmark(NAME signal_filter_bench SOURCES benchmarks/section_bench.cpp DEPS signal-filter)
# Three of the examples take their filters from filter-design, which is built on this library.
vtr_example(NAME filter_hum SOURCES examples/filter_hum.cpp DEPS filter-design signal-filter wav
  OUTPUT examples/filter_hum.out DRIVER examples/filter_hum.py)
vtr_example(NAME filter_sensor SOURCES examples/filter_sensor.cpp DEPS filter-design signal-filter
  OUTPUT examples/filter_sensor.out FOOTPRINT signal-filter)
vtr_example(NAME filter_picture SOURCES examples/filter_picture.cpp DEPS signal-filter
  OUTPUT examples/filter_picture.svg)
vtr_example(NAME filter_heart SOURCES examples/filter_heart.cpp DEPS filter-design signal-filter
  OUTPUT examples/filter_heart.out)
vtr_example(NAME filter_steep SOURCES examples/filter_steep.cpp DEPS signal-filter
  OUTPUT examples/filter_steep.out)
vtr_example(NAME filter_switch SOURCES examples/filter_switch.cpp DEPS signal-filter
  OUTPUT examples/filter_switch.out)
vtr_example(NAME filter_refused SOURCES examples/filter_refused.cpp DEPS signal-filter
  OUTPUT examples/filter_refused.out)
