cmake_minimum_required(VERSION 3.28)
project(vtr-allocators-hosted VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME allocators-hosted KIND hosted DEPS allocators SOURCES src/mmap_provider.cpp)
vtr_test(NAME allocators_hosted_test SOURCES tests/mmap_provider_test.cpp DEPS allocators-hosted)
