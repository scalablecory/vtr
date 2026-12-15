cmake_minimum_required(VERSION 3.28)
project(vtr-stability VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME stability KIND portable HEADER_ONLY DEPS core wide fmath telemetry charconv)
vtr_test(NAME stability_test SOURCES tests/stability_test.cpp DEPS stability TIMEOUT 300)
vtr_test(NAME confidence_test SOURCES tests/confidence_test.cpp DEPS stability TIMEOUT 300)
vtr_test(NAME stability_windowed_test SOURCES tests/windowed_test.cpp DEPS stability)
vtr_test(NAME total_edf_test SOURCES tests/total_edf_test.cpp DEPS stability TIMEOUT 600)
vtr_benchmark(NAME stability_bench SOURCES benchmarks/stability_bench.cpp DEPS stability)
vtr_example(NAME stability_example SOURCES examples/adev_report.cpp DEPS stability
            RUN FOOTPRINT stability)
