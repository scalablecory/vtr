cmake_minimum_required(VERSION 3.28)
project(vtr-pwm VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# PWM concepts (decision 0088): channels whose waveform changes at a period boundary, an
# apply that completes when it is in effect, the update slot drivers share, a simulated
# controller with faults, and the contract suite.
vtr_library(NAME pwm KIND portable HEADER_ONLY DEPS core coro time async-io)
vtr_test(NAME pwm_test SOURCES tests/pwm_test.cpp DEPS pwm)
vtr_test(NAME pwm_say_test SOURCES tests/pwm_say_test.cpp DEPS pwm)
vtr_test(NAME pwm_inverted_test SOURCES tests/pwm_inverted_test.cpp DEPS pwm executor)
vtr_benchmark(NAME pwm_bench SOURCES benchmarks/pwm_bench.cpp DEPS pwm)
vtr_example(NAME pwm_servo SOURCES examples/pwm_servo.cpp DEPS pwm executor
  OUTPUT examples/pwm_servo.out FOOTPRINT pwm)
vtr_example(NAME pwm_fan SOURCES examples/pwm_fan.cpp DEPS pwm executor
  OUTPUT examples/pwm_fan.out)
vtr_example(NAME pwm_cooler SOURCES examples/pwm_cooler.cpp examples/pwm_cooler.hpp
  DEPS pwm executor i2c pools simulation ti OUTPUT examples/pwm_cooler.out)
vtr_example(NAME pwm_pi SOURCES examples/pwm_pi.cpp
  DEPS pwm executor bcm2835 i2c pools ti time BOARD aarch64)
vtr_example(NAME pwm_pico2 SOURCES examples/pwm_pico2.cpp examples/pwm_pico2.hpp
  examples/pwm_cooler.hpp DEPS pwm executor pico2 ti BOARD arm)
vtr_test(NAME pwm_pico2_test SOURCES tests/pwm_pico2_test.cpp
  DEPS pwm executor pico2 ti async-io core)
