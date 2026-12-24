cmake_minimum_required(VERSION 3.28)
project(vtr-random-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME random-windows KIND hosted DEPS random SOURCES src/bcrypt.cpp)
target_link_libraries(vtr_random_windows PUBLIC bcrypt)
vtr_test(NAME random_windows_test SOURCES tests/random_windows_test.cpp DEPS random-windows)
vtr_benchmark(NAME bcrypt_bench SOURCES benchmarks/bcrypt_bench.cpp DEPS random-windows)
vtr_example(NAME bcrypt_example SOURCES examples/bcrypt_example.cpp DEPS random-windows
  OUTPUT examples/bcrypt_example.out)
