cmake_minimum_required(VERSION 3.28)
project(vtr-secrets-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME secrets-windows KIND hosted DEPS core random random-windows secrets
  SOURCES src/files.cpp src/console.cpp src/place.cpp)
target_link_libraries(vtr_secrets_windows PUBLIC advapi32)
vtr_test(NAME secrets_windows_test SOURCES tests/secrets_windows_test.cpp DEPS secrets-windows)
# The programs of secrets are the same on every system.
set(secrets ../../../libraries/security/secrets)
vtr_benchmark(NAME secrets_windows_bench SOURCES ${secrets}/benchmarks/secrets_bench.cpp
  DEPS secrets-windows)
vtr_example(NAME secrets_windows_first SOURCES ${secrets}/examples/secrets_first.cpp
  DEPS secrets-windows random-system OUTPUT ${secrets}/examples/secrets_first.out
  DRIVER ${secrets}/examples/secrets_first.py)
