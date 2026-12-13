cmake_minimum_required(VERSION 3.28)
project(vtr-gpsdo VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME gpsdo KIND portable HEADER_ONLY
            DEPS core fmath linalg timebase robust estimation servo stability)
vtr_test(NAME gpsdo_test SOURCES tests/gpsdo_test.cpp DEPS gpsdo clocksim TIMEOUT 1800)
vtr_test(NAME gpsdo_capture_test SOURCES tests/capture_test.cpp DEPS gpsdo clocksim TIMEOUT 600)
vtr_fuzz(NAME gpsdo_capture_fuzz SOURCES fuzz/capture_fuzz.cpp DEPS gpsdo
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_test(NAME gpsdo_ensemble_test SOURCES tests/clock_ensemble_test.cpp DEPS gpsdo clocksim
         TIMEOUT 1800)
vtr_benchmark(NAME gpsdo_bench SOURCES benchmarks/gpsdo_bench.cpp DEPS gpsdo)
vtr_example(NAME gpsdo_example SOURCES examples/disciplined_ocxo.cpp DEPS gpsdo clocksim
            RUN FOOTPRINT gpsdo)
