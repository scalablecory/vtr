cmake_minimum_required(VERSION 3.28)
project(vtr-clocksim VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME clocksim KIND portable HEADER_ONLY
            DEPS core fmath linalg estimation nmea time timebase)
vtr_test(NAME clocksim_test SOURCES tests/clocksim_test.cpp DEPS clocksim stability TIMEOUT 300)
vtr_test(NAME clocksim_bench_test SOURCES tests/clocksim_bench_test.cpp DEPS clocksim stability)
# The GPSDO HAT's twin (hat.hpp): its parts read back through gpsdo's capture path, and the
# closed loop with gpsdo's discipline and servo's two-DAC actuator.
vtr_test(NAME clocksim_hat_test SOURCES tests/hat_test.cpp DEPS clocksim gpsdo TIMEOUT 300)
vtr_test(NAME clocksim_hat_loop_test SOURCES tests/hat_loop_test.cpp
         DEPS clocksim gpsdo servo stability)
# The closed loop runs days of one-second updates through header-only code: optimized in
# every preset, as gpsdo_test is (-ffp-contract=off keeps the arithmetic as written). 171 s
# at -O0 under the outer tier's load, 11 s at -O2 alone at load 4 (2026-12-13).
if(TARGET clocksim_hat_loop_test)
  target_compile_options(clocksim_hat_loop_test PRIVATE -O2)
endif()
vtr_benchmark(NAME clocksim_bench SOURCES benchmarks/clocksim_bench.cpp DEPS clocksim)
vtr_example(NAME clocksim_first SOURCES examples/clocksim_first.cpp DEPS clocksim
  OUTPUT examples/clocksim_first.out FOOTPRINT clocksim)
vtr_example(NAME clocksim_board SOURCES examples/clocksim_board.cpp DEPS clocksim
  OUTPUT examples/clocksim_board.out)
# Two of the examples test a loop, and take servo's.
vtr_example(NAME clocksim_outage SOURCES examples/clocksim_outage.cpp DEPS clocksim servo
  OUTPUT examples/clocksim_outage.svg)
vtr_example(NAME clocksim_hundred SOURCES examples/clocksim_hundred.cpp DEPS clocksim servo
  OUTPUT examples/clocksim_hundred.out)
