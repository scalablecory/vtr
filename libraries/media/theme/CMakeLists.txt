cmake_minimum_required(VERSION 3.28)
project(vtr-theme VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME theme KIND portable HEADER_ONLY DEPS color charconv fmath)
