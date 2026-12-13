cmake_minimum_required(VERSION 3.28)
project(vtr-servo VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME servo KIND portable HEADER_ONLY DEPS core fmath linalg estimation)
vtr_test(NAME servo_test SOURCES tests/servo_test.cpp DEPS servo)
vtr_test(NAME two_dac_test SOURCES tests/servo_two_dac_test.cpp DEPS servo clocksim)
vtr_benchmark(NAME servo_bench SOURCES benchmarks/servo_bench.cpp DEPS servo)
vtr_example(NAME servo_example SOURCES examples/steer.cpp DEPS servo RUN FOOTPRINT servo)
