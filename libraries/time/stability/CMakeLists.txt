cmake_minimum_required(VERSION 3.28)
project(vtr-stability VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME stability KIND portable HEADER_ONLY
  DEPS core wide fmath telemetry charconv timebase)
vtr_test(NAME stability_test SOURCES tests/stability_test.cpp DEPS stability TIMEOUT 300)
vtr_test(NAME confidence_test SOURCES tests/confidence_test.cpp DEPS stability TIMEOUT 300)
vtr_test(NAME stability_windowed_test SOURCES tests/windowed_test.cpp DEPS stability)
vtr_test(NAME stability_steadiness_test SOURCES tests/stability_steadiness_test.cpp DEPS stability)
if(TARGET stability_steadiness_test)
  # It measures 6000 made-up records: 40 s at -O0.
  target_compile_options(stability_steadiness_test PRIVATE -O2)
  # Emulated, 90 s even so. There it measures fewer: the arithmetic is the same to the bit.
  if(CMAKE_CROSSCOMPILING_EMULATOR)
    target_compile_definitions(stability_steadiness_test PRIVATE VTR_FEWER_RECORDS)
  endif()
endif()
vtr_test(NAME total_edf_test SOURCES tests/total_edf_test.cpp DEPS stability TIMEOUT 600)
vtr_benchmark(NAME stability_bench SOURCES benchmarks/stability_bench.cpp DEPS stability)
# The driver makes the clocks that the examples measure; ARGS says which.
vtr_example(NAME stability_first SOURCES examples/stability_first.cpp DEPS stability robust
  OUTPUT examples/stability_first.out DRIVER examples/stability_clocks.py ARGS holes
  FOOTPRINT stability)
vtr_example(NAME stability_odd_days SOURCES examples/stability_first.cpp DEPS stability robust
  OUTPUT examples/stability_odd_days.out DRIVER examples/stability_clocks.py ARGS short)
vtr_example(NAME stability_three SOURCES examples/stability_three.cpp DEPS stability
  OUTPUT examples/stability_three.svg DRIVER examples/stability_clocks.py ARGS three)
vtr_example(NAME stability_holdover SOURCES examples/stability_holdover.cpp DEPS stability
  OUTPUT examples/stability_holdover.out DRIVER examples/stability_clocks.py ARGS day)
vtr_example(NAME stability_known SOURCES examples/stability_known.cpp DEPS stability
  OUTPUT examples/stability_known.out)
