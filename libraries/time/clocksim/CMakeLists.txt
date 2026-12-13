cmake_minimum_required(VERSION 3.28)
project(vtr-clocksim VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME clocksim KIND portable HEADER_ONLY DEPS core fmath linalg estimation)
vtr_test(NAME clocksim_test SOURCES tests/clocksim_test.cpp DEPS clocksim stability TIMEOUT 300)
# The GPSDO HAT's twin (hat.hpp): its parts read back through gpsdo's capture path, and the
# closed loop with gpsdo's discipline and servo's two-DAC actuator.
vtr_test(NAME clocksim_hat_test SOURCES tests/hat_test.cpp DEPS clocksim gpsdo TIMEOUT 300)
vtr_test(NAME clocksim_hat_loop_test SOURCES tests/hat_loop_test.cpp
         DEPS clocksim gpsdo servo stability TIMEOUT 1800)
vtr_benchmark(NAME clocksim_bench SOURCES benchmarks/clocksim_bench.cpp DEPS clocksim)
vtr_example(NAME clocksim_example SOURCES examples/free_run.cpp DEPS clocksim
            RUN FOOTPRINT clocksim)
