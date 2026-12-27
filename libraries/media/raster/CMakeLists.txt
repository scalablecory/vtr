cmake_minimum_required(VERSION 3.28)
project(vtr-raster VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME raster KIND portable HEADER_ONLY DEPS core fmath)
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr-wasm.cmake)
  vtr_browser_benchmark(NAME raster_bench SOURCES benchmarks/raster_bench.cpp DEPS raster fmath)
  if(TARGET raster_bench_browser)
    # Of canvas it takes light.hpp alone: the library's sources need log's memory, which has no form
    # for 32-bit WebAssembly.
    target_include_directories(raster_bench_browser
      PRIVATE ${VTR_ROOT}/libraries/media/canvas/include)
  endif()
  return()
endif()

vtr_test(NAME raster_test SOURCES tests/raster_test.cpp DEPS raster)
vtr_test(NAME raster_input_test SOURCES tests/raster_input_test.cpp DEPS raster)
vtr_fuzz(NAME raster_fuzz SOURCES fuzz/raster_fuzz.cpp DEPS raster
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)

vtr_benchmark(NAME raster_bench SOURCES benchmarks/raster_bench.cpp DEPS raster canvas fmath
  COUNTS benchmarks/counts.json)

vtr_example(NAME raster_first SOURCES examples/raster_first.cpp DEPS raster
  OUTPUT examples/raster_first.out FOOTPRINT raster)
vtr_example(NAME raster_display SOURCES examples/raster_display.cpp DEPS raster canvas
  OUTPUT examples/raster_display.svg)
vtr_example(NAME raster_file SOURCES examples/raster_file.cpp DEPS raster
  OUTPUT examples/raster_file.out)
