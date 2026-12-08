cmake_minimum_required(VERSION 3.28)
project(vtr-telemetry VERSION 0.3.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME telemetry KIND portable HEADER_ONLY DEPS core)
vtr_example(NAME telemetry_example SOURCES examples/telemetry_example.cpp DEPS telemetry RUN FOOTPRINT telemetry)
vtr_test(NAME telemetry_test SOURCES tests/telemetry_test.cpp DEPS telemetry)
vtr_benchmark(NAME telemetry_bench SOURCES benchmarks/telemetry_bench.cpp DEPS telemetry)
