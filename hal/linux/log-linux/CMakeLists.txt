cmake_minimum_required(VERSION 3.28)
project(vtr-log-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME log-linux KIND hosted DEPS log time SOURCES src/linux.cpp)
vtr_test(NAME log_linux_test SOURCES tests/log_linux_test.cpp DEPS log-linux)
vtr_test(NAME log_linux_logger_test SOURCES tests/log_linux_logger_test.cpp DEPS log-linux)
vtr_benchmark(NAME log_linux_bench SOURCES benchmarks/log_linux_bench.cpp DEPS log-linux)
vtr_example(NAME log_linux_first SOURCES examples/log_linux_first.cpp DEPS log-system
  OUTPUT examples/log_linux_first.out)
vtr_example(NAME log_linux_example SOURCES examples/stderr_log.cpp DEPS log-linux
  OUTPUT examples/stderr_log.out FOOTPRINT log-linux)
