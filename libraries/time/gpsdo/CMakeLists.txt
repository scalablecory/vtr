cmake_minimum_required(VERSION 3.28)
project(vtr-gpsdo VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME gpsdo KIND portable HEADER_ONLY
            DEPS core fmath linalg timebase robust estimation servo stability)
vtr_test(NAME gpsdo_test SOURCES tests/gpsdo_test.cpp DEPS gpsdo clocksim TIMEOUT 60)
if(TARGET gpsdo_test)
  # The twin runs days of one-second loop updates. The loop, the filters and the twin are
  # all header-only, so the test is optimized in every preset, debug included: 64 s at
  # -O0 on linux-gcc alone at load 9 (182 s in CI); at -O2 16 s, and 38 s on linux-asan,
  # at load 6 (2026-12-12).
  # -ffp-contract=off (vtr_profile) keeps the arithmetic as written at either level.
  target_compile_options(gpsdo_test PRIVATE -O2)
endif()
vtr_test(NAME gpsdo_capture_test SOURCES tests/capture_test.cpp DEPS gpsdo clocksim TIMEOUT 600)
vtr_fuzz(NAME gpsdo_capture_fuzz SOURCES fuzz/capture_fuzz.cpp DEPS gpsdo
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_test(NAME gpsdo_ensemble_test SOURCES tests/clock_ensemble_test.cpp DEPS gpsdo clocksim
         TIMEOUT 1800)
vtr_benchmark(NAME gpsdo_bench SOURCES benchmarks/gpsdo_bench.cpp DEPS gpsdo)
vtr_example(NAME gpsdo_example SOURCES examples/disciplined_ocxo.cpp DEPS gpsdo clocksim
            RUN FOOTPRINT gpsdo)
