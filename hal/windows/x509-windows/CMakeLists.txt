cmake_minimum_required(VERSION 3.28)
project(vtr-x509-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME x509-windows KIND hosted DEPS core x509 SOURCES src/system_anchors.cpp)
target_link_libraries(vtr_x509_windows PUBLIC crypt32 advapi32)
vtr_test(NAME x509_windows_test SOURCES tests/x509_windows_test.cpp DEPS x509-windows)
vtr_test(NAME x509_windows_asking_test SOURCES tests/x509_windows_asking_test.cpp
  DEPS x509-windows)
vtr_test(NAME x509_windows_marks_test SOURCES tests/x509_windows_marks_test.cpp
  DEPS x509-windows)
# Reads this machine's list, which Microsoft changes at any time: a program to run by hand.
vtr_example(NAME x509_windows_compare SOURCES tests/x509_windows_compare.cpp DEPS x509-windows)
vtr_benchmark(NAME x509_windows_bench SOURCES benchmarks/x509_windows_bench.cpp
  DEPS x509-windows)
vtr_example(NAME x509_windows_first SOURCES examples/x509_windows_first.cpp DEPS x509-windows
  OUTPUT examples/x509_windows_first.out)
