cmake_minimum_required(VERSION 3.28)
project(vtr-throw-trace VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The stack trace of a failure thrown through vtr::raise (decision 0105): the capture
# defines core's weak observer, so it is linked only into a program that calls find().
vtr_library(NAME throw-trace KIND portable DEPS core SOURCES src/capture.cpp)
vtr_test(NAME throw_trace_test SOURCES tests/throw_trace_test.cpp DEPS throw-trace)
vtr_benchmark(NAME throw_trace_bench SOURCES benchmarks/throw_trace_bench.cpp DEPS throw-trace)
# The example raises and prints its trace's addresses. That a program without find() links
# none of the capture is web's gate (web_footprint_unused) and hello-web's.
vtr_example(NAME throw_trace_example SOURCES examples/throw_trace_example.cpp DEPS throw-trace
  RUN FOOTPRINT throw-trace)
