cmake_minimum_required(VERSION 3.28)
project(vtr-random-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME random-linux KIND hosted HEADER_ONLY DEPS random)
vtr_test(NAME random_linux_test SOURCES tests/getrandom_test.cpp DEPS random-linux)
