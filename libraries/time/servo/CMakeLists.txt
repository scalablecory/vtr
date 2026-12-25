cmake_minimum_required(VERSION 3.28)
project(vtr-servo VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME servo KIND portable HEADER_ONLY 
  DEPS core fmath linalg estimation timebase)
vtr_test(NAME servo_test SOURCES tests/servo_test.cpp DEPS servo)
vtr_test(NAME servo_steering_test SOURCES tests/servo_steering_test.cpp DEPS servo clocksim)
vtr_test(NAME two_dac_test SOURCES tests/servo_two_dac_test.cpp DEPS servo clocksim)
vtr_benchmark(NAME servo_bench SOURCES benchmarks/servo_bench.cpp DEPS servo)
vtr_example(NAME servo_steer SOURCES examples/steer.cpp DEPS servo clocksim
  OUTPUT examples/steer.out)
vtr_example(NAME servo_valve SOURCES examples/servo_valve.cpp DEPS servo
  OUTPUT examples/servo_valve.out FOOTPRINT servo)
vtr_example(NAME servo_limit SOURCES examples/servo_limit.cpp DEPS servo
  OUTPUT examples/servo_limit.svg)
vtr_example(NAME servo_between SOURCES examples/servo_between.cpp DEPS servo
  OUTPUT examples/servo_between.out)
vtr_example(NAME servo_knob SOURCES examples/servo_knob.cpp DEPS servo
  OUTPUT examples/servo_knob.out)
vtr_example(NAME servo_trouble SOURCES examples/servo_trouble.cpp DEPS servo clocksim
  OUTPUT examples/servo_trouble.out)
