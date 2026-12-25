cmake_minimum_required(VERSION 3.28)
project(vtr-filter-design VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME filter-design KIND portable HEADER_ONLY DEPS fmath signal-filter)
vtr_test(NAME filter_design_test SOURCES tests/test.cpp DEPS filter-design)
vtr_test(NAME filter_design_named_test SOURCES tests/filter_design_named_test.cpp
  DEPS filter-design)
vtr_benchmark(NAME filter_design_bench SOURCES benchmarks/bench.cpp DEPS filter-design)
vtr_example(NAME design_first SOURCES examples/design_first.cpp DEPS filter-design
  OUTPUT examples/design_first.out FOOTPRINT filter-design)
vtr_example(NAME design_picture SOURCES examples/design_picture.cpp DEPS filter-design
  OUTPUT examples/design_picture.svg)
vtr_example(NAME design_equalizer SOURCES examples/design_equalizer.cpp DEPS filter-design
  OUTPUT examples/design_equalizer.out)
vtr_example(NAME design_cut SOURCES examples/design_cut.cpp DEPS filter-design
  OUTPUT examples/design_cut.out)
vtr_example(NAME design_circuit SOURCES examples/design_circuit.cpp DEPS filter-design
  OUTPUT examples/design_circuit.out)
vtr_example(NAME design_refused SOURCES examples/design_refused.cpp DEPS filter-design
  OUTPUT examples/design_refused.out)
