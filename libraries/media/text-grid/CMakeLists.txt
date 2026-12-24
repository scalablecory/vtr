cmake_minimum_required(VERSION 3.28)
project(vtr-text-grid VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME text-grid KIND portable DEPS core log
  SOURCES src/grid.cpp src/paint.cpp src/log_sink.cpp)
vtr_test(NAME text_grid_test SOURCES tests/text_grid_test.cpp DEPS text-grid)
vtr_test(NAME text_grid_log_test SOURCES tests/text_grid_log_test.cpp DEPS text-grid executor)
vtr_test(NAME text_grid_pixels_test SOURCES tests/text_grid_pixels_test.cpp DEPS text-grid)
vtr_fuzz(NAME text_grid_render_fuzz SOURCES fuzz/render_fuzz.cpp DEPS text-grid
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME text_grid_bench SOURCES benchmarks/text_grid_bench.cpp
  benchmarks/paint_passes.cpp DEPS text-grid)
if(TARGET text_grid_bench)
  add_test(NAME text_grid_paint_passes_smoke COMMAND text_grid_bench --paint-passes-quick)
  set_tests_properties(text_grid_paint_passes_smoke PROPERTIES
    LABELS "bench-smoke;build-target:text_grid_bench" TIMEOUT 60)
endif()
vtr_example(NAME grid_first SOURCES examples/grid_first.cpp DEPS text-grid
  OUTPUT examples/grid_first.out)
vtr_example(NAME grid_picture SOURCES examples/grid_picture.cpp DEPS text-grid
  OUTPUT examples/grid_picture.svg)
vtr_example(NAME grid_lcd SOURCES examples/grid_lcd.cpp DEPS text-grid
  OUTPUT examples/grid_lcd.out FOOTPRINT text-grid)
vtr_example(NAME grid_log SOURCES examples/grid_log.cpp DEPS text-grid executor
  OUTPUT examples/grid_log.out)
vtr_example(NAME grid_refused SOURCES examples/grid_refused.cpp DEPS text-grid
  OUTPUT examples/grid_refused.out)
