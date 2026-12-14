cmake_minimum_required(VERSION 3.28)
project(vtr-web VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME web KIND portable DEPS core allocators uri http
  SOURCES src/negotiate.cpp src/respond.cpp)
vtr_test(NAME web_test SOURCES tests/web_test.cpp DEPS web)
vtr_test(NAME web_bind_test SOURCES tests/web_bind_test.cpp DEPS web)
vtr_test(NAME web_predicates_test SOURCES tests/web_predicates_test.cpp DEPS web)
