cmake_minimum_required(VERSION 3.28)
project(vtr-audio-dynamics VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio-dynamics KIND portable HEADER_ONLY DEPS core fmath filter-design signal-filter signal-envelope gain-curve)
vtr_test(NAME dynamics_test SOURCES tests/test.cpp DEPS audio-dynamics)
vtr_test(NAME dynamics_control_test SOURCES tests/control.cpp DEPS audio-dynamics)
vtr_benchmark(NAME dynamics_bench SOURCES benchmarks/bench.cpp DEPS audio-dynamics)
vtr_example(NAME band_first SOURCES examples/band_first.cpp DEPS audio-dynamics audio wav
  OUTPUT examples/band_first.out DRIVER examples/band_first.py)
vtr_example(NAME band_steady SOURCES examples/band_steady.cpp DEPS audio-dynamics audio
  OUTPUT examples/band_steady.out)
vtr_example(NAME band_notes SOURCES examples/band_notes.cpp DEPS audio-dynamics
  OUTPUT examples/band_notes.out FOOTPRINT audio-dynamics)
vtr_example(NAME band_picture SOURCES examples/band_picture.cpp DEPS audio-dynamics
  OUTPUT examples/band_picture.svg)
vtr_example(NAME band_punch SOURCES examples/band_punch.cpp DEPS audio-dynamics
  OUTPUT examples/band_punch.out)
vtr_example(NAME band_duck SOURCES examples/band_duck.cpp DEPS audio-dynamics audio
  OUTPUT examples/band_duck.out)
vtr_example(NAME band_refused SOURCES examples/band_refused.cpp DEPS audio-dynamics
  OUTPUT examples/band_refused.out)
