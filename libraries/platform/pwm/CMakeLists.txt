cmake_minimum_required(VERSION 3.28)
project(vtr-pwm VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# PWM concepts (decision 0088): channels whose waveform changes at a period boundary, an
# apply that completes when it is in effect, the update slot drivers share, a simulated
# controller with faults, and the contract suite.
vtr_library(NAME pwm KIND portable HEADER_ONLY DEPS core coro time async-io)
vtr_test(NAME pwm_test SOURCES tests/pwm_test.cpp DEPS pwm)
vtr_benchmark(NAME pwm_bench SOURCES benchmarks/pwm_bench.cpp DEPS pwm)
vtr_example(NAME pwm_example SOURCES examples/pwm_example.cpp DEPS pwm RUN FOOTPRINT pwm)
