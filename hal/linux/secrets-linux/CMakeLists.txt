cmake_minimum_required(VERSION 3.28)
project(vtr-secrets-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME secrets-linux KIND hosted DEPS core random random-linux secrets
  SOURCES src/files.cpp src/console.cpp)
vtr_test(NAME secrets_linux_test SOURCES tests/secrets_linux_test.cpp DEPS secrets-linux)
