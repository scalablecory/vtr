cmake_minimum_required(VERSION 3.28)
project(vtr-secrets-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME secrets-linux KIND hosted DEPS core random random-linux secrets
  SOURCES src/files.cpp src/console.cpp src/place.cpp)
vtr_test(NAME secrets_linux_test SOURCES tests/secrets_linux_test.cpp DEPS secrets-linux)
vtr_test(NAME secrets_linux_calls_test SOURCES tests/secrets_linux_calls_test.cpp
         DEPS secrets-linux)
# The programs of secrets are the same on every system.
set(secrets ../../../libraries/security/secrets)
vtr_benchmark(NAME secrets_linux_bench SOURCES ${secrets}/benchmarks/secrets_bench.cpp
  DEPS secrets-linux)
vtr_example(NAME secrets_linux_first SOURCES ${secrets}/examples/secrets_first.cpp
  DEPS secrets-linux random-system OUTPUT ${secrets}/examples/secrets_first.out
  DRIVER ${secrets}/examples/secrets_first.py)
