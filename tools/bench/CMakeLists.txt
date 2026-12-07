cmake_minimum_required(VERSION 3.28)
project(vtr-bench VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)
vtr_library(NAME bench KIND tool HEADER_ONLY)
