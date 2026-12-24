cmake_minimum_required(VERSION 3.28)
project(vtr-color VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME color KIND portable HEADER_ONLY DEPS fmath)
vtr_test(NAME color_test SOURCES tests/color_test.cpp DEPS color)
vtr_benchmark(NAME color_bench SOURCES benchmarks/color_bench.cpp DEPS color)
vtr_example(NAME color_first SOURCES examples/color_first.cpp DEPS color
  OUTPUT examples/color_first.out FOOTPRINT color)
vtr_example(NAME color_picture SOURCES examples/color_picture.cpp DEPS color
  OUTPUT examples/color_picture.svg)
vtr_example(NAME color_tints SOURCES examples/color_tints.cpp DEPS color
  OUTPUT examples/color_tints.out)
vtr_example(NAME color_chart SOURCES examples/color_chart.cpp DEPS color
  OUTPUT examples/color_chart.out)
vtr_example(NAME color_text SOURCES examples/color_text.cpp DEPS color
  OUTPUT examples/color_text.out)
vtr_example(NAME color_panel SOURCES examples/color_panel.cpp DEPS color
  OUTPUT examples/color_panel.out)
vtr_example(NAME color_lab SOURCES examples/color_lab.cpp DEPS color
  OUTPUT examples/color_lab.out)
