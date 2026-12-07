cmake_minimum_required(VERSION 3.28)
project(vtr-telemetry VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME telemetry KIND portable HEADER_ONLY DEPS core)
