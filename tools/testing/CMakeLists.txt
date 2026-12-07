cmake_minimum_required(VERSION 3.28)
project(vtr-testing VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME testing KIND tool SOURCES src/testing.cpp)
add_library(vtr_testing_main STATIC src/main.cpp)
target_link_libraries(vtr_testing_main PUBLIC vtr_testing)
add_library(vtr_fuzz_replay STATIC src/fuzz_replay.cpp)
