cmake_minimum_required(VERSION 3.28)
project(vtr-telemetry VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME telemetry KIND portable HEADER_ONLY DEPS core)
vtr_example(NAME telemetry_example SOURCES examples/telemetry_example.cpp DEPS telemetry
  OUTPUT examples/telemetry_example.out FOOTPRINT telemetry)
vtr_example(NAME telemetry_cinema SOURCES examples/telemetry_cinema.cpp examples/cinema.hpp
  DEPS telemetry OUTPUT examples/telemetry_cinema.out)
vtr_example(NAME telemetry_doors SOURCES examples/telemetry_doors.cpp DEPS telemetry
  OUTPUT examples/telemetry_doors.out)
vtr_example(NAME telemetry_live SOURCES examples/telemetry_live.cpp DEPS telemetry
  OUTPUT examples/telemetry_live.out)
vtr_example(NAME telemetry_names SOURCES examples/telemetry_names.cpp DEPS telemetry
  OUTPUT examples/telemetry_names.out)
vtr_example(NAME telemetry_cinema_test SOURCES examples/telemetry_cinema_test.cpp
  DEPS telemetry OUTPUT examples/telemetry_cinema_test.out)
vtr_test(NAME telemetry_test SOURCES tests/telemetry_test.cpp DEPS telemetry)
vtr_benchmark(NAME telemetry_bench SOURCES benchmarks/telemetry_bench.cpp DEPS telemetry)
