cmake_minimum_required(VERSION 3.28)
project(vtr-ip VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME ip KIND portable HEADER_ONLY DEPS core async-io)
vtr_test(NAME ip_test SOURCES tests/ip_test.cpp DEPS ip)
